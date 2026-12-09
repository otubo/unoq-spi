#!/bin/bash
set -euo pipefail

BIN="$1"

test -x "$BIN"
test ! -e /dev/unoq-modem
test ! -L /dev/unoq-modem

if pgrep -x unoq-modemd || pgrep -x openocd; then
    echo "ERROR: Device busy"
    exit 1
fi

LOG=$(mktemp)

"$BIN" > "$LOG" 2>&1 &
PID=$!

cleanup() {
    kill -TERM "$PID" 2>/dev/null || true
    wait "$PID" || true
    echo "=== DAEMON FINAL STATISTICS ==="
    cat "$LOG"
    rm -f "$LOG"
    gpioinfo -c gpiochip1 70
}

trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

for i in $(seq 1 100); do
    if grep -q 'UNOQ MODEM DAEMON: READY' "$LOG"; then
        break
    fi
    kill -0 "$PID"
    sleep 0.05
done

grep 'UNOQ MODEM DAEMON: READY' "$LOG"

python3 -u - <<'PYTHON'
import os
import tty
import time
import select
import random

rng = random.Random(20261208)
sizes = [1, 2, 3, 7, 15, 31, 32, 33, 63, 64, 65,
         127, 128, 129, 191, 255, 256]

fd = os.open("/dev/unoq-modem", os.O_RDWR | os.O_NONBLOCK)
import termios
tty.setraw(fd, termios.TCSANOW)

if select.select([fd], [], [], 0.2)[0]:
    extra = os.read(fd, 4096)
    raise RuntimeError(f"Unexpected initial RX: {extra.hex()}")

total = 0
start = time.monotonic()

try:
    for i in range(1024):
        size = sizes[i % len(sizes)]
        payload = rng.randbytes(size)
        received = bytearray()

        assert os.write(fd, payload) == size
        deadline = time.monotonic() + 2

        while len(received) < size:
            remaining = deadline - time.monotonic()

            if remaining <= 0:
                break

            if select.select([fd], [], [], remaining)[0]:
                received.extend(os.read(fd, size - len(received)))

        if received != payload:
            print(f"FAIL iteration={i} size={size} received={len(received)}")
            print(f"Expected: {payload.hex()}")
            print(f"Received: {received.hex()}")
            raise SystemExit(1)

        total += size

        if (i + 1) % 128 == 0:
            print(f"PASS: {i + 1} blocks, {total} bytes")

        if i % 17 == 0:
            time.sleep(0.020)

    elapsed = time.monotonic() - start
    print(f"Verified bytes: {total}")
    print(f"Elapsed: {elapsed:.3f}s")
    print(f"Throughput: {total * 8 / elapsed:.0f} bit/s")
    if select.select([fd], [], [], 0.2)[0]:
        extra = os.read(fd, 4096)
        raise RuntimeError(f"Unexpected trailing RX: {extra.hex()}")
    print("VARIABLE UART PTY: PASS")

finally:
    os.close(fd)
PYTHON
