#!/usr/bin/env python3

import os
import pty
import tty
import time
import select
import signal
import sys
from pathlib import Path

directory = Path(sys.argv[1])

serial = os.open(
    "/dev/unoq-modem",
    os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK
)

tty.setraw(serial)

masters = []
slaves = []
names = []
counts = [0, 0]

for _ in range(2):
    master, slave = pty.openpty()
    tty.setraw(slave)
    os.set_blocking(master, False)
    masters.append(master)
    slaves.append(slave)
    names.append(os.ttyname(slave))


stop_deadline = None


def stop(signum, frame):
    global stop_deadline

    if stop_deadline is None:
        stop_deadline = time.monotonic() + 5


signal.signal(signal.SIGTERM, stop)
signal.signal(signal.SIGINT, stop)


def write_all(fd, data):
    deadline = time.monotonic() + 3

    while data:
        remaining = deadline - time.monotonic()

        if remaining <= 0:
            raise TimeoutError("Write timeout")

        if select.select([], [fd], [], remaining)[1]:
            try:
                n = os.write(fd, data)
                data = data[n:]
            except BlockingIOError:
                continue


def hardware_transfer(data):
    write_all(serial, data)

    received = bytearray()
    deadline = time.monotonic() + 3

    while len(received) < len(data):
        remaining = deadline - time.monotonic()

        if remaining <= 0:
            raise TimeoutError("Hardware relay timeout")

        if select.select([serial], [], [], remaining)[0]:
            try:
                received.extend(
                    os.read(serial, len(data) - len(received))
                )
            except BlockingIOError:
                continue

    if received != data:
        raise RuntimeError("Hardware payload corruption")

    return received


tmp = directory / "ports.tmp"
tmp.write_text(" ".join(names) + "\n")
tmp.rename(directory / "ports")

print("PPP HARDWARE RELAY: READY", flush=True)

turn = 0

try:
    while True:
        if stop_deadline is not None:
            if time.monotonic() >= stop_deadline:
                raise TimeoutError("Relay drain timeout")

        readable, _, _ = select.select(
            masters, [], [], 0.1
        )

        if stop_deadline is not None and not readable:
            print("RELAY DRAIN: PASS", flush=True)
            break

        for offset in range(2):
            i = (turn + offset) % 2

            if masters[i] not in readable:
                continue

            try:
                data = os.read(masters[i], 1024)
            except BlockingIOError:
                continue

            if not data:
                continue

            echoed = hardware_transfer(data)
            write_all(masters[1 - i], echoed)

            counts[i] += len(data)
            turn = 1 - i
            break

finally:
    print(f"PPP A -> B hardware bytes: {counts[0]}")
    print(f"PPP B -> A hardware bytes: {counts[1]}")
    print(f"Total hardware bytes: {sum(counts)}")

    for fd in masters + slaves + [serial]:
        os.close(fd)
