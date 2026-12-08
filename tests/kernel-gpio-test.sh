#!/bin/bash

set -euo pipefail

BUS=/sys/bus/spi
DEV="$BUS/devices/spi0.0"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"

if [[ "$(basename "$(readlink -f "$DEV/driver")")" != "spidev" ]]; then
    echo "Unexpected current driver"
    exit 1
fi

if [[ -n "$(cat "$DEV/driver_override")" ]]; then
    echo "Unexpected driver override"
    exit 1
fi

if fuser /dev/spidev0.0 >/dev/null 2>&1; then
    echo "SPI device is busy"
    exit 1
fi

cleanup() {
    echo "=== RESTORING SPIDEV ==="

    if [[ -L "$BUS/drivers/unoq_gpio/spi0.0" ]]; then
        echo spi0.0 > "$BUS/drivers/unoq_gpio/unbind"
    fi

    if [[ -d /sys/module/unoq_gpio ]]; then
        rmmod unoq_gpio
    fi

    printf '\n' > "$DEV/driver_override"

    if [[ ! -L "$DEV/driver" ]]; then
        echo spi0.0 > "$BUS/drivers/spidev/bind"
    fi

    readlink -f "$DEV/driver"
    ls -l /dev/spidev0.0
}

trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

echo "=== LOADING MODULE ==="
insmod "$ROOT/kernel/unoq_gpio.ko"

echo "=== SWITCHING DRIVER ==="
echo unoq_gpio > "$DEV/driver_override"
echo spi0.0 > "$BUS/drivers/spidev/unbind"

echo "=== BINDING UNOQ SPI ==="
echo spi0.0 > "$BUS/drivers/unoq_gpio/bind"

echo "=== CURRENT DRIVER ==="
readlink -f "$DEV/driver"

echo "=== GPIO CONTROLLERS ==="
gpiodetect
echo "=== GPIO LINES ==="
gpioinfo
echo "=== KERNEL LOG ==="
dmesg | tail -25
