"""Wi-Fi backend regression tests. No system profiles or radio changes."""
import http.client
import json
from pathlib import Path
import sys
import tempfile
import threading
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "web"))
import upstream
import wifi


class Bus:
    def __init__(self, state):
        self.state = state
        self.calls = []

    def call_sync(self, _, path, interface, method, params, *args):
        self.calls.append((method, params))
        if method == "AddAndActivateConnection2":
            return wifi.VAR("(ooa{sv})", ("/profile", "/active", {}))
        if method == "Get":
            return wifi.VAR("(v)", (wifi.VAR("u", self.state),))
        return wifi.VAR("()", ())


class Profiles(unittest.TestCase):
    def setUp(self):
        self.dev = Mock()
        self.dev.get_path.return_value = "/device"
        self.data = dict(ssid="Lab", security="wpa-psk", password="test-only-secret", hidden=True)

    def test_new_and_failed_activation(self):
        for state, final in [(2, "Save"), (4, "Delete")]:
            bus = Bus(state)
            with patch.object(wifi.Gio, "bus_get_sync", return_value=bus):
                if state == 2:
                    wifi.new_connection(self.data, self.dev)
                else:
                    with self.assertRaises(wifi.WifiError):
                        wifi.new_connection(self.data, self.dev)
            settings, _, _, options = bus.calls[0][1].unpack()
            self.assertEqual(options["persist"], "memory")
            self.assertEqual(settings["802-11-wireless-security"]["psk"], self.data["password"])
            self.assertEqual(settings["connection"]["interface-name"], "wlan0")
            self.assertTrue(settings["802-11-wireless"]["hidden"])
            self.assertEqual(bus.calls[-1][0], final)

    def test_password_validation(self):
        with self.assertRaises(wifi.WifiError):
            wifi.new_connection(dict(self.data, password="short"), self.dev)

    def test_operations(self):
        with patch.object(wifi.NM.Client, "new") as client, patch.object(wifi, "profiles", return_value={"profile": Mock()}), patch.object(wifi, "nmcli") as cmd:
            client.return_value.get_device_by_iface.return_value = self.dev
            for action, expected in [
                ({"action":"scan"}, ("-t","-f","SSID","device","wifi","list","ifname","wlan0","--rescan","yes")),
                ({"action":"disconnect"}, ("device","disconnect","wlan0")),
                ({"action":"connect","id":"profile"}, ("connection","up","uuid","profile","ifname","wlan0")),
                ({"action":"forget","id":"profile"}, ("connection","delete","uuid","profile")),
                ({"action":"auto","id":"profile","enabled":False}, ("connection","modify","uuid","profile","connection.autoconnect","no")),
                ({"action":"radio","enabled":False}, ("radio","wifi","off")),
            ]:
                wifi.change(action)
                cmd.assert_called_with(*expected)
            with self.assertRaises(wifi.WifiError):
                wifi.change({"action":"forget","id":"unknown"})
            ipv4 = dict(action="ipv4",id="profile",method="manual",address="192.0.2.2/24",gateway="192.0.2.1",dns="192.0.2.1")
            wifi.change(ipv4)
            self.assertIn("192.0.2.2/24", cmd.call_args.args)
            with self.assertRaises(wifi.WifiError):
                wifi.change(dict(ipv4,dns="invalid"))


class HTTP(unittest.TestCase):
    def test_routes(self):
        with upstream.ThreadingHTTPServer(("127.0.0.1",0),upstream.Handler) as server:
            thread=threading.Thread(target=server.serve_forever)
            thread.start()
            def request(method,path,headers=None,data=None):
                c=http.client.HTTPConnection(*server.server_address,timeout=2)
                h={"Host":"127.0.0.1","X-UNOQ-Action":"wifi","Origin":"http://127.0.0.1","Content-Type":"application/json"}
                h.update(headers or {})
                c.request(method,path,body=json.dumps(data) if data is not None else None,headers=h)
                r=c.getresponse()
                result=r.status,r.read()
                c.close()
                return result
            try:
                self.assertIn(b"Saved networks",request("GET","/wifi")[1])
                with patch.object(wifi,"snapshot",return_value={"radio":True}):
                    self.assertEqual(request("GET","/api/wifi")[0],200)
                    self.assertEqual(request("GET","/api/wifi",{"Host":"bad.test"})[0],403)
                self.assertEqual(request("POST","/api/wifi",{"Origin":"http://bad.test"},{} )[0],403)
                self.assertEqual(request("POST","/api/wifi",data=[])[0],400)
                with tempfile.TemporaryFile() as lock, patch("builtins.open",return_value=lock), patch.object(wifi,"change") as change:
                    self.assertEqual(request("POST","/api/wifi",data={"action":"scan"})[0],200)
                    change.assert_called_once_with({"action":"scan"})
            finally:
                server.shutdown()
                thread.join()


if __name__ == "__main__":
    unittest.main()
