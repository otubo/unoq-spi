#!/usr/bin/env python3

import os
import sys
import tty
import time
import select

port = sys.argv[1]

fd = os.open(port, os.O_RDWR | os.O_NOCTTY)
tty.setraw(fd)

apn = os.environ.get("UNOQ_APN") or "internet"

responses = {
    "AT": "OK",
    "ATE0": "OK",
    "AT+CPIN?": "+CPIN: READY\r\n\r\nOK",
    "AT+CSQ": "+CSQ: 25,99\r\n\r\nOK",
    "AT+CEREG?": "+CEREG: 0,1\r\n\r\nOK",
    "AT+CGATT?": "+CGATT: 1\r\n\r\nOK",
    f'AT+CGDCONT=1,"IP","{apn}"': "OK",
}

print("VIRTUAL LTE MODEM: COMMAND MODE", flush=True)

command = bytearray()
deadline = time.monotonic() + 60

while True:
    remaining = deadline - time.monotonic()

    if remaining <= 0:
        raise TimeoutError("AT command timeout")

    if not select.select([fd], [], [], remaining)[0]:
        continue

    char = os.read(fd, 1)

    if not char:
        raise RuntimeError("Serial disconnected")

    if char == b"\n":
        continue

    if char != b"\r":
        command.extend(char)

        if len(command) > 1024:
            raise RuntimeError("AT command too long")

        continue

    if not command:
        continue

    cmd = command.decode("ascii").strip()
    command.clear()

    print(f"HOST -> MODEM: {cmd}", flush=True)

    if cmd == "ATD*99#":
        response = "CONNECT"
    else:
        response = responses.get(cmd, "ERROR")

    reply = ("\r\n" + response + "\r\n").encode("ascii")

    while reply:
        count = os.write(fd, reply)
        reply = reply[count:]

    print(f"MODEM -> HOST: {response}", flush=True)

    if response == "CONNECT":
        break

print("VIRTUAL LTE MODEM: DATA MODE", flush=True)

os.close(fd)

os.execv("/usr/sbin/pppd", [
    "pppd",
    port,
    "115200",
    "local",
    "noauth",
    "nocrtscts",
    "noccp",
    "noipv6",
    "novj",
    "noipdefault",
    "nodefaultroute",
    "nodetach",
    "debug",
    "ip-up-script", "/bin/true",
    "ip-down-script", "/bin/true",
    "10.203.0.2:10.203.0.1",
])
