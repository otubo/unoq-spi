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

## Build and stage the modem daemon

On the target Linux system, install GNU make, a C compiler, the Linux
userspace headers and the libc development headers (including libutil
on systems that package it separately). Then run from the checkout:

```sh
make modemd
make install-modemd DESTDIR="$PWD/build/stage"
```

The staged tree contains the daemon and the systemd unit. An administrator
can deploy these two files during a maintenance window:

```sh
sudo systemctl stop unoq-modemd.service
sudo install -o root -g root -m 0755 build/stage/usr/local/sbin/unoq-modemd /usr/local/sbin/unoq-modemd
sudo install -o root -g root -m 0644 build/stage/etc/systemd/system/unoq-modemd.service /etc/systemd/system/unoq-modemd.service
sudo systemctl daemon-reload
sudo systemctl start unoq-modemd.service
systemctl show unoq-modemd.service -p Type -p ActiveState -p Result
test -c /dev/unoq-modem
```

When replacing an existing deployment, save both installed files before
stopping the service so they can be restored together. Stop any PPP client
or test gateway that is using the transport before replacing the daemon.
The virtual LTE gateway is a lab fixture and runs separately.

Run `scripts/unoq-modem-status` from the checkout for the service state,
restart count, readiness protocol and PTY presence. A zero exit status
means the service is active and the endpoint exists. It does not assert
that a SIM is registered or that the data path is working.

For an AT modem that supports PPP, point pppd's connect command at
`scripts/unoq-modem-chat APN` using an absolute script path and your
carrier APN. The helper requires a ready SIM before dialing. A locked
SIM must be unlocked through the modem's supported procedure first.

For the simulated bridge gateway, UNOQ_PPP_RATE_KBIT optionally sets
the CAKE shaping rate on both PPP endpoints. Load sch_cake first.
Leaving the variable unset preserves the default queues. The hardware
acceptance measurements are recorded in the engineering journal.

Set UNOQ_APN when invoking the simulated bridge gateway to exercise the
configurable AT/PPP helper and the virtual modem with the same test APN.
The default lab chat profile remains available when this is unset.

## USB upstream selector

The mobile web panel uses the board's existing usb-ethernet, usb-dhcp
and unoq-router units. Wi-Fi must already be associated and provide
the preferred IPv4 default route. The Wi-Fi button restores forwarding,
the configured router rules and DHCP as needed. LTE is reserved.
The socket listens on TCP port 80 on usb0 only. A directly connected
USB client can apply the Wi-Fi setting.

To deploy the panel on a configured board from this checkout:

    sudo install -d /usr/local/lib/unoq-upstream
    sudo install -m 0644 web/index.html web/wifi.html web/upstream.py web/wifi.py /usr/local/lib/unoq-upstream/
    sudo install -m 0644 systemd/unoq-upstream.{service,socket} /etc/systemd/system/
    sudo systemctl daemon-reload
    sudo systemctl enable --now unoq-upstream.socket

Open the USB gateway's numeric IPv4 address over HTTP in Safari. To
stop serving the panel, disable and stop the socket and stop the service.

### Board Wi-Fi settings

Open **Configure Wi-Fi networks** in the USB panel. Search for nearby
networks, join an open or WPA/WPA2/WPA3 Personal network, enter a hidden
SSID, reconnect or forget a saved station profile, toggle the radio or
set autoconnect. Existing enterprise station profiles can be activated.
IPv4 and DNS changes on a saved profile take effect on reconnection.
The upstream selector and LTE placeholder are independent of this page.

The board requires NetworkManager, nmcli and the Python GObject bindings
for NM 1.0 (Debian packages python3-gi and gir1.2-nm-1.0). NetworkManager
owns saved profiles. New credentials travel in the USB HTTP request and
then over the local system bus. The API never returns a saved password.
Use the USB panel when changing the network carrying management SSH.
