#!/usr/bin/env python3
"""USB-only upstream selection for the UNO Q router."""
import fcntl
import ipaddress
import json
import socket
import subprocess
import sys
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import wifi

WIFI_PAGE = Path(__file__).with_name("wifi.html").read_bytes()
PAGE = Path(__file__).with_name("index.html").read_bytes()
IP = "/usr/sbin/ip"
NFT = "/usr/sbin/nft"
SYSTEMCTL = "/usr/bin/systemctl"
ROUTER = "unoq-router.service"
DHCP = "usb-dhcp.service"


def run(*args):
    return subprocess.run(args, capture_output=True, text=True, timeout=8, check=True).stdout


def active(unit):
    return subprocess.run([SYSTEMCTL, "is-active", "--quiet", unit], timeout=4).returncode == 0


def has_rule(family, table, chain, fragments):
    try:
        lines = run(NFT, "list", "chain", family, table, chain).splitlines()
    except subprocess.CalledProcessError:
        return False
    return any(all(fragment in line for fragment in fragments) for line in lines)


def status():
    addr = json.loads(run(IP, "-j", "-4", "addr", "show", "dev", "usb0"))[0]["addr_info"]
    network = str(ipaddress.ip_interface(f"{addr[0]['local']}/{addr[0]['prefixlen']}").network) if addr else ""
    route = json.loads(run(IP, "-j", "-4", "route", "show", "default"))
    wifi = bool(route) and min(route, key=lambda r: r.get("metric", 0)).get("dev") == "wlan0"
    forwarding = Path("/proc/sys/net/ipv4/ip_forward").read_text().strip() == "1"
    rules = bool(network) and (
        has_rule("inet", "unoq_router", "forward", ('iifname "usb0"', 'oifname "wlan0"', "ip saddr " + network + " ", " accept"))
        and has_rule("inet", "unoq_router", "forward", ('iifname "wlan0"', 'oifname "usb0"', "ip daddr " + network + " ", "established", " accept"))
        and has_rule("ip", "unoq_nat", "postrouting", ('oifname "wlan0"', "ip saddr " + network + " ", " masquerade"))
    )
    return dict(wifi=wifi, forwarding=forwarding, rules=rules, dhcp=active(DHCP), router=active(ROUTER))


def enable_wifi():
    with open("/run/lock/unoq-gateway.lock", "a") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            return 409, "O gateway está ocupado. Tente novamente depois do teste."
        state = status()
        if not state["wifi"]:
            return 409, "Conecte o EDUARDUINO ao Wi-Fi para usar esta saída."
        if not state["forwarding"]:
            run("/usr/sbin/sysctl", "-w", "net.ipv4.ip_forward=1")
        if not state["router"] or not state["rules"]:
            run(SYSTEMCTL, "restart" if state["router"] else "start", ROUTER)
        if not state["dhcp"]:
            run(SYSTEMCTL, "start", DHCP)
        if not all(status().values()):
            return 503, "O roteamento USB ainda não está pronto."
        return 200, "Wi-Fi selecionado. O tráfego USB usa a saída Wi-Fi."


class Handler(BaseHTTPRequestHandler):
    def reply(self, code, body, kind="application/json"):
        if kind == "application/json":
            body = json.dumps(body).encode()
        self.send_response(code)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("Content-Security-Policy", "default-src 'self'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; frame-ancestors 'none'; base-uri 'none'")
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.path == "/":
            return self.reply(200, PAGE, "text/html; charset=utf-8")
        if self.path == "/wifi":
            return self.reply(200, WIFI_PAGE, "text/html; charset=utf-8")
        if self.path == "/api/wifi":
            if not self.local_host() or self.headers.get("X-UNOQ-Action") != "wifi":
                return self.reply(403, {})
            try:
                return self.reply(200, wifi.snapshot())
            except (ValueError, OSError, wifi.GLib.Error):
                return self.reply(503, {"message": "Não foi possível consultar o Wi-Fi."})
        if self.path != "/api/status":
            return self.reply(404, {})
        try:
            self.reply(200, status())
        except (OSError, ValueError, IndexError, subprocess.SubprocessError):
            self.reply(503, {"message": "Não foi possível consultar a placa."})

    def local_host(self):
        local = self.connection.getsockname()[0]
        return self.headers.get("Host") in (local, local + ":80")

    def wifi_change(self):
        try:
            length = int(self.headers.get("Content-Length", "0"))
            if not 0 < length <= 4096 or self.headers.get_content_type() != "application/json":
                return self.reply(400, {"message": "Solicitação inválida."})
            self.connection.settimeout(8)
            data = json.loads(self.rfile.read(length))
            if not isinstance(data, dict):
                raise ValueError()
            with open("/run/lock/unoq-gateway.lock", "a") as lock:
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
                wifi.change(data)
            return self.reply(200, {"message": "Configuração aplicada."})
        except BlockingIOError:
            return self.reply(409, {"message": "Outra operação está em andamento."})
        except wifi.WifiError as error:
            return self.reply(400, {"message": str(error)})
        except (ValueError, UnicodeError):
            return self.reply(400, {"message": "Dados inválidos."})
        except (OSError, subprocess.SubprocessError, wifi.GLib.Error):
            return self.reply(503, {"message": "O gerenciador Wi-Fi não concluiu a operação."})

    def do_POST(self):
        if self.path not in ("/api/upstream/wifi", "/api/wifi"):
            return self.reply(404, {})
        if (not self.local_host()
                or self.headers.get("Origin") != "http://" + self.headers.get("Host", "")
                or self.headers.get("X-UNOQ-Action") != "wifi"):
            return self.reply(403, {})
        if self.path == "/api/wifi":
            return self.wifi_change()
        try:
            code, message = enable_wifi()
        except (OSError, ValueError, IndexError, subprocess.SubprocessError):
            code, message = HTTPStatus.SERVICE_UNAVAILABLE, "Falha ao aplicar a configuração Wi-Fi."
        self.reply(code, {"message": message})

    def log_message(self, fmt, *args):
        pass


if __name__ == "__main__":
    with ThreadingHTTPServer(("", 0), Handler, bind_and_activate=False) as server:
        server.socket.close()
        server.socket = socket.socket(fileno=3)
        server.serve_forever()
