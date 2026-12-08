# Arduino UNO Q Native Linux GPIO Driver

An experimental Linux kernel driver exposing the
STM32U585 GPIO controller through the internal SPI
connection of the Arduino UNO Q.

## Architecture

Linux userspace (libgpiod)
        |
Linux gpiolib
        |
unoq_gpio kernel module
        |
CRC-protected binary protocol
        |
Qualcomm GENI SPI controller
        |
STM32U585 / Zephyr
        |
Arduino GPIO headers

## Features

- Native Linux gpio_chip registration
- Six remotely controlled GPIO lines
- GPIO input, output and readback
- Serialized SPI transactions
- CRC-16/CCITT-FALSE frame validation
- 32-bit sequence identifiers
- Firmware capability negotiation
- MCU-side transport statistics
- Reversible SPI driver binding
- No Linux kernel rebuild required

## Supported GPIOs

| Offset | Arduino pin | STM32 GPIO |
|--------|-------------|------------|
| 0      | D7          | PB2        |
| 1      | D2          | PB3        |
| 2      | D3          | PB0        |
| 3      | D6          | PB1        |
| 4      | D8          | PB4        |
| 5      | D9          | PB8        |

## Validated environment

- Arduino UNO Q
- Qualcomm QRB2210
- STM32U585 Cortex-M33
- Linux 7.0.0-g122c2c22d838
- Arduino Zephyr Core 1.1.0
- libgpiod 2.2.1
- GCC 14.2.0
- MCU firmware 0.3.0
- Protocol version 1

## Build

Install the headers matching the running kernel:

    sudo apt-get install linux-headers-$(uname -r)

Build the kernel modules:

    make -C /lib/modules/$(uname -r)/build \
        M="$PWD/kernel" modules

Build the userspace diagnostic client:

    gcc -Wall -Wextra -Werror -O2 \
        linux/unoqctl.c -o linux/unoqctl

## Firmware

Build and upload firmware/unoq_mcu/unoq_mcu.ino
using Arduino CLI and the arduino:zephyr:unoq FQBN.

Copy include/unoq_protocol.h into the staged sketch
directory before compilation.

The current driver requires firmware 0.3.0 or a
compatible implementation of protocol v1.

## Usage

Enable the controller:

    sudo ./scripts/unoq-gpio on

Discover its dynamically assigned gpiochip:

    gpiodetect

Example, assuming gpiochip3:

    sudo gpioset -c gpiochip3 D7=1

Stop gpioset before requesting the same line again.

Read a GPIO:

    sudo gpioget -c gpiochip3 D7

Disable the controller and restore spidev:

    sudo ./scripts/unoq-gpio off

Stop GPIO consumers before disabling the driver.

## Measured performance

Echo transport benchmarks, 16-byte frames:

| Requested clock | Valid throughput | Errors |
|-----------------|------------------|--------|
| 1 MHz           | 49.34 KiB/s      | 0/100000 |
| 4 MHz           | 76.67 KiB/s      | 0/100000 |
| 5 MHz           | 79.56 KiB/s      | 0/100000 |

Native kernel SPI benchmark at 4 MHz:

- Average transfer latency: 98.413 us
- Verified responses: 1000/1000

Binary protocol benchmark:

- 10000 successful PING operations
- Zero unexpected CRC or SPI errors
- Successful CRC fault injection and recovery

Raw benchmark results are available under tests/.

## Limitations

This is an experimental proof of concept.

- GPIO electrical validation is still pending.
- No GPIO interrupt support.
- No I2C or PWM integration yet.
- No automatic MCU reset recovery.
- No atomic multi-line GPIO operations.
- SPI DMA is not implemented.
- Arduino Router RPC coexistence is not fully tested.
- No automatic activation at boot.

## Roadmap

- Shared transport and peripheral driver architecture
- GPIO interrupts
- Native Linux I2C and PWM controllers
- Device Tree integration
- High-speed SPI with DMA
- Larger transport frames
- Experimental networking data plane

## Author

Eduardo Otubo

## License

See SPDX identifiers in the source files.
