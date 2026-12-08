#!/bin/bash

set -euo pipefail

N="${1:?Usage: flash-bulk.sh <frame-size>}"

case "$N" in
    256|512|1000) ;;
    *) echo "Unsupported frame size"; exit 1 ;;
esac

cd "$(dirname "$0")/.."

W="${UNOQ_BUILD_DIR:-$HOME/unoq-builds/cache-experiment}"
V=arduino_uno_q_stm32u585xx

CORE="$HOME/.arduino15/packages/arduino/hardware/zephyr/1.1.0"
EXP="${UNOQ_EXPERIMENTAL_CORE:-$W/core}"
STOCK="$W/core-stock-bulk-$N"
DEST="${BULK_DEST:-$W/bulk-$N}"

test -d "$CORE"
test -d "$EXP"
test ! -e "$STOCK"

if pgrep -x openocd >/dev/null; then
    echo "OpenOCD already running"
    exit 1
fi

mkdir -p "$DEST/spi_bulk"

sed "s/size_t N = 256;/size_t N = $N;/" \
    firmware/spi_bulk/spi_bulk.ino \
    > "$DEST/spi_bulk/spi_bulk.ino"

gcc -O2 -Wall -Wextra -DN="$N" \
    linux/spi_bulk.c \
    -o "$DEST/spi_bulk_host"

(
    mv "$CORE" "$STOCK"

    restore() {
        if [[ -d "$CORE" ]]; then
            mv "$CORE" "$EXP"
        fi
        mv "$STOCK" "$CORE"
    }

    trap restore EXIT

    mv "$EXP" "$CORE"

    arduino-cli compile \
        --fqbn arduino:zephyr:unoq \
        --output-dir "$DEST/build" \
        "$DEST/spi_bulk"
)

sudo /opt/openocd/bin/openocd \
    -d2 \
    -s /opt/openocd \
    -s /opt/openocd/share/openocd/scripts \
    -f openocd_gpiod.cfg \
    -c "set filename0 $EXP/firmwares/zephyr-$V.elf" \
    -c "set filename1 $DEST/build/spi_bulk.ino.elf-zsk.bin" \
    -f "$EXP/variants/$V/flash_sketch.cfg"

echo "BULK $N FLASH: COMPLETE"

sleep 2

sudo "$DEST/spi_bulk_host" 4000000 1000 1000
sudo "$DEST/spi_bulk_host" 16000000 100 10000
sudo "$DEST/spi_bulk_host" 16000000 0 10000
