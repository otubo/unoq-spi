#!/usr/bin/env python3
"""USB-only upstream selection for the UNO Q router."""
import fcntl
import ipaddress
import json
import socket
import subprocess
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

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
        if self.path != "/api/status":
            return self.reply(404, {})
        try:
            self.reply(200, status())
        except (OSError, ValueError, IndexError, subprocess.SubprocessError):
            self.reply(503, {"message": "Não foi possível consultar a placa."})

    def do_POST(self):
        if self.path != "/api/upstream/wifi":
            return self.reply(404, {})
        local = self.connection.getsockname()[0]
        if (self.headers.get("Host") not in (local, local + ":80")
                or self.headers.get("Origin") != "http://" + self.headers.get("Host", "")
                or self.headers.get("X-UNOQ-Action") != "wifi"):
            return self.reply(403, {})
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
