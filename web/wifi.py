"""NetworkManager operations scoped to the board's Wi-Fi station interface."""
import ipaddress
import re
import subprocess
import time
import uuid

import gi
gi.require_version("NM", "1.0")
from gi.repository import Gio, GLib, NM

IFACE = "wlan0"
BUS = "org.freedesktop.NetworkManager"
ROOT = "/org/freedesktop/NetworkManager"
VAR = GLib.Variant


class WifiError(ValueError):
    pass


def nmcli(*args):
    result = subprocess.run(["/usr/bin/nmcli", "--wait", "25", *args],
                            capture_output=True, timeout=30)
    if result.returncode:
        raise WifiError("NetworkManager could not complete the operation. Check the network and try again.")


def ssid_text(setting):
    data = setting.get_ssid()
    return bytes(data.get_data()).decode("utf-8", "replace") if data else ""


def security(ap):
    flags = int(ap.get_rsn_flags()) | int(ap.get_wpa_flags())
    f = getattr(NM, "80211ApSecurityFlags")
    if flags & int(f.KEY_MGMT_802_1X):
        return "enterprise"
    if flags & int(f.KEY_MGMT_SAE):
        return "sae"
    if flags & int(f.KEY_MGMT_PSK):
        return "wpa-psk"
    if flags or int(ap.get_flags()) & 1:
        return "other"
    return "open"


def profiles(client):
    return {p.get_uuid(): p for p in client.get_connections()
            if p.get_setting_wireless() and p.get_interface_name() in (None, IFACE)
            and p.get_setting_wireless().get_mode() in (None, "infrastructure")}


def snapshot():
    client = NM.Client.new(None)
    dev = client.get_device_by_iface(IFACE)
    if not dev:
        raise WifiError("Wi-Fi interface unavailable.")
    active = dev.get_active_connection()
    config = dev.get_ip4_config()
    nets = {}
    for ap in dev.get_access_points():
        name, kind = ssid_text(ap), security(ap)
        if not name:
            continue
        key = (name, kind)
        if key not in nets or nets[key]["signal"] < ap.get_strength():
            nets[key] = dict(ssid=name, security=kind, signal=ap.get_strength())
    saved = []
    for uid, p in profiles(client).items():
        ip = p.get_setting_ip4_config()
        security_setting = p.get_setting_wireless_security()
        key_mgmt = security_setting.get_key_mgmt() if security_setting else "open"
        kind = {"wpa-eap": "enterprise", "ieee8021x": "enterprise"}.get(key_mgmt, key_mgmt)
        saved.append(dict(security=kind, id=uid, name=p.get_id(), ssid=ssid_text(p.get_setting_wireless()),
                          auto=p.get_setting_connection().get_autoconnect(),
                          method=ip.get_method() if ip else "",
                          address=", ".join(f"{ip.get_address(i).get_address()}/{ip.get_address(i).get_prefix()}" for i in range(ip.get_num_addresses())) if ip else "",
                          gateway=(ip.get_gateway() or "") if ip else "",
                          dns=", ".join(ip.get_dns(i) for i in range(ip.get_num_dns())) if ip else "",
                          active=bool(active and active.get_uuid() == uid)))
    return dict(networks=sorted(nets.values(), key=lambda n: -n["signal"]), saved=saved,
                radio=client.wireless_get_enabled(), connected=bool(active and dev.get_state() == NM.DeviceState.ACTIVATED),
                ssid=ssid_text(dev.get_active_access_point()) if dev.get_active_access_point() else "",
                addresses=[a.get_address() for a in config.get_addresses()] if config else [],
                dns=list(config.get_nameservers()) if config else [])


def new_connection(data, dev):
    name, mode, password = data.get("ssid"), data.get("security"), data.get("password", "")
    if not isinstance(name, str) or not 1 <= len(name.encode()) <= 32 or "\0" in name:
        raise WifiError("Enter a network name of up to 32 bytes.")
    if mode not in ("open", "wpa-psk", "sae") or not isinstance(password, str):
        raise WifiError("Network type not supported for a new profile.")
    if mode == "wpa-psk" and not (8 <= len(password.encode()) <= 63 or re.fullmatch("[0-9A-Fa-f]{64}", password)):
        raise WifiError("Check the WPA password length.")
    if mode == "sae" and not 1 <= len(password.encode()) <= 63:
        raise WifiError("Enter the WPA3 password.")
    uid = str(uuid.uuid4())
    settings = {"connection": {"type": VAR("s", "802-11-wireless"), "uuid": VAR("s", uid),
                               "id": VAR("s", name), "interface-name": VAR("s", IFACE),
                               "autoconnect": VAR("b", data.get("auto") is not False)},
                "802-11-wireless": {"ssid": VAR("ay", name.encode()), "mode": VAR("s", "infrastructure"),
                                    "hidden": VAR("b", data.get("hidden") is True)}}
    if mode != "open":
        settings["802-11-wireless-security"] = {"key-mgmt": VAR("s", mode), "psk": VAR("s", password)}
    bus = Gio.bus_get_sync(Gio.BusType.SYSTEM, None)
    def call(path, interface, method, params=None):
        return bus.call_sync(BUS, path, interface, method, params, None,
                             Gio.DBusCallFlags.NONE, 15000, None).unpack()
    params = VAR("(a{sa{sv}}ooa{sv})", (settings, dev.get_path(), "/", {"persist": VAR("s", "memory")}))
    profile, active, _ = call(ROOT, BUS, "AddAndActivateConnection2", params)
    try:
        until = time.monotonic() + 40
        while time.monotonic() < until:
            state, = call(active, "org.freedesktop.DBus.Properties", "Get",
                          VAR("(ss)", (BUS + ".Connection.Active", "State")))
            if state == 2:
                call(profile, BUS + ".Settings.Connection", "Save")
                return
            if state in (3, 4):
                break
            time.sleep(.4)
        raise WifiError("Connection failed. Check the password and signal.")
    except Exception:
        try:
            call(profile, BUS + ".Settings.Connection", "Delete")
        except GLib.Error:
            pass
        raise


def change(data):
    action = data.get("action")
    client = NM.Client.new(None)
    dev = client.get_device_by_iface(IFACE)
    if not dev:
        raise WifiError("Wi-Fi interface unavailable.")
    if action == "scan":
        nmcli("-t", "-f", "SSID", "device", "wifi", "list", "ifname", IFACE, "--rescan", "yes")
    elif action == "disconnect":
        nmcli("device", "disconnect", IFACE)
    elif action == "radio" and isinstance(data.get("enabled"), bool):
        if any(isinstance(d, NM.DeviceWifi) and d.get_iface() != IFACE for d in client.get_devices()):
            raise WifiError("The board has other Wi-Fi interfaces.")
        nmcli("radio", "wifi", "on" if data["enabled"] else "off")
    elif action == "join":
        new_connection(data, dev)
    else:
        uid = data.get("id")
        if not isinstance(uid, str) or uid not in profiles(client):
            raise WifiError("Wi-Fi profile unavailable.")
        if action == "connect":
            nmcli("connection", "up", "uuid", uid, "ifname", IFACE)
        elif action == "forget":
            nmcli("connection", "delete", "uuid", uid)
        elif action == "ipv4":
            method = data.get("method")
            if method not in ("auto", "manual"):
                raise WifiError("Select DHCP or manual IPv4 configuration.")
            try:
                addresses = [str(ipaddress.IPv4Interface(v.strip())) for v in data["address"].split(",") if v.strip()] if method == "manual" else []
                gateway = str(ipaddress.IPv4Address(data["gateway"])) if method == "manual" and data.get("gateway") else ""
                dns = [str(ipaddress.IPv4Address(v.strip())) for v in data["dns"].split(",") if v.strip()]
            except (ValueError, KeyError, AttributeError):
                raise WifiError("Check the IPv4 address, prefix, gateway and DNS.") from None
            if method == "manual" and not addresses:
                raise WifiError("Enter an address with a prefix, for example 192.0.2.2/24.")
            nmcli("connection", "modify", "uuid", uid, "ipv4.method", method,
                  "ipv4.addresses", ",".join(addresses), "ipv4.gateway", gateway,
                  "ipv4.dns", ",".join(dns), "ipv4.ignore-auto-dns", "yes" if dns else "no")
        elif action == "auto" and isinstance(data.get("enabled"), bool):
            nmcli("connection", "modify", "uuid", uid, "connection.autoconnect", "yes" if data["enabled"] else "no")
        else:
            raise WifiError("Unknown operation.")
