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

echo "=== NATIVE GPIO FUNCTIONAL TEST ==="

CHIP=$(gpiodetect | awk \
    '$2 == "[unoq-stm32-gpio]" {print $1}')

[[ -n "$CHIP" ]]

echo "Controller: $CHIP"

check_value() {
    local expected="$1"
    local actual

    actual=$(gpioget -c "$CHIP" \
        --as-is --numeric D7)

    echo "Expected: $expected, actual: $actual"

    [[ "$actual" == "$expected" ]]
}

echo "=== OUTPUT HIGH ==="
gpioset -c "$CHIP" -p 100ms -t 0 D7=1
check_value 1

echo "=== OUTPUT LOW ==="
gpioset -c "$CHIP" -p 100ms -t 0 D7=0
check_value 0

echo "=== TOGGLE VIA SET CALLBACK ==="
gpioset -c "$CHIP" -t 100ms,0 D7=0
check_value 1

echo "=== TOGGLE BACK ==="
gpioset -c "$CHIP" -t 100ms,0 D7=1
check_value 0

echo "=== RESTORE INPUT ==="
gpioget -c "$CHIP" D7
gpioinfo -c "$CHIP"

echo "=== ALL GPIO TESTS PASSED ==="

echo "=== KERNEL LOG ==="
dmesg | tail -25
