#!/bin/bash

set -euo pipefail

cd "$(dirname "$0")/.."

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

sudo -v

SRC=linux/unoqctl.c

grep -nE '4000000|speed_hz' "$SRC"

grep -Eq '\b4000000[uUlL]*\b' "$SRC" || {
    echo "Cannot locate SPI clock constant"
    exit 1
}

for HZ in 1000000 4000000 5000000 6000000 \
          8000000 10000000 12000000 16000000; do

    echo
    echo "================================"
    echo "SPI FREQUENCY: $HZ Hz"
    echo "================================"

    sed -E "s/\b4000000[uUlL]*\b/$HZ/g" "$SRC" |
        gcc -O2 -Wall \
            -I "$PWD/linux" \
            -I "$PWD/include" \
            -x c - -o "$TMP/unoqctl"

    TIMEFORMAT='Elapsed: %3R seconds'

    if { time sudo timeout 60s "$TMP/unoqctl" stress; } \
        2>&1 | tee "$TMP/result"; then

        if grep -q '^Passed: 10000/10000' "$TMP/result" &&
           grep -q '^Failed: 0' "$TMP/result"; then
            echo "FREQUENCY $HZ: PASS"
        else
            echo "FREQUENCY $HZ: FAIL"
            break
        fi
    else
        echo "FREQUENCY $HZ: FAIL"
        break
    fi

    sleep 1
done

echo
echo "=== RECOVERY TEST AT 4 MHz ==="
sleep 2
sudo timeout 10s ./linux/unoqctl ping
sudo timeout 10s ./linux/unoqctl stats
