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

    local chip
    chip=$(gpiodetect | awk \
        '$2 == "[unoq-stm32-gpio]" {print $1}')

    if [[ -n "$chip" ]]; then
        gpioget -c "$chip" D7 D2 D3 D6 D8 D9 \
            || echo "WARNING: GPIO input reset failed"
    fi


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


CHIP=$(gpiodetect | awk \
    '$2 == "[unoq-stm32-gpio]" {print $1}')

[[ -n "$CHIP" ]]

gpiodetect
gpioinfo -c "$CHIP"

PINS=(D7 D2 D3 D6 D8 D9)

check_value() {
    local pin="$1"
    local expected="$2"
    local actual

    actual=$(gpioget -c "$CHIP" \
        --as-is --numeric "$pin")

    [[ "$actual" == "$expected" ]]

    echo "$pin: expected=$expected actual=$actual PASS"
}

for pin in "${PINS[@]}"; do
    echo "=== TESTING $pin ==="

    gpioset -c "$CHIP" -p 10ms -t 0 "$pin=1"
    check_value "$pin" 1

    gpioset -c "$CHIP" -t 10ms,0 "$pin=1"
    check_value "$pin" 0
done

echo "=== INDEPENDENT LINE STATE TEST ==="

gpioset -c "$CHIP" -p 10ms -t 0 \
    D7=1 D2=0 D3=1 D6=0 D8=1 D9=0

for i in "${!PINS[@]}"; do
    check_value "${PINS[$i]}" "$((1 - i % 2))"
done

gpioset -c "$CHIP" -p 10ms -t 0 \
    D7=0 D2=1 D3=0 D6=1 D8=0 D9=1

for i in "${!PINS[@]}"; do
    check_value "${PINS[$i]}" "$((i % 2))"
done

echo "=== RESTORING INPUT MODE ==="

gpioget -c "$CHIP" "${PINS[@]}"
gpioinfo -c "$CHIP"

echo "=== ALL MULTI-GPIO TESTS PASSED ==="

echo "=== KERNEL LOG ==="
dmesg | tail -25
