#!/bin/bash

set -euo pipefail

W="$HOME/unoq-builds/experiment.mCWM89"
BENCH="$W/bulk-1000/spi_bulk_host"

test -x "$BENCH"

sudo -v

for HZ in 16000000 18000000 20000000 \
          22000000 24000000; do

    echo
    echo "=== CLOCK: $HZ Hz ==="

    if ! sudo timeout 30s "$BENCH" "$HZ" 0 10000; then
        echo "FAILED AT $HZ Hz"
        break
    fi

    sleep 1
done

echo
echo "=== RECOVERY AT 16 MHz ==="

sleep 2
sudo timeout 30s "$BENCH" 16000000 0 10000

