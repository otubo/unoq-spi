// SPDX-License-Identifier: GPL-2.0

#include <Arduino.h>
#include <zephyr/device.h>
#include <zephyr/drivers/spi.h>

#include "unoq_protocol_v2.h"

#define SPI_PEER DT_COMPAT_GET_ANY_STATUS_OKAY(zephyr_spi_slave)

static const struct device *const bus =
    DEVICE_DT_GET(DT_BUS(SPI_PEER));

static constexpr size_t N = UNOQ_V2_FRAME_SIZE;

alignas(16) static uint8_t tx[N];
alignas(16) static uint8_t rx[N];

static struct spi_config cfg = {};
static struct spi_buf tbuf = {tx, N};
static struct spi_buf rbuf = {rx, N};
static struct spi_buf_set tset = {&tbuf, 1};
static struct spi_buf_set rset = {&rbuf, 1};

static bool ready = false;

static void control_frame(uint8_t opcode)
{
    struct unoq_v2_meta m = {};

    m.channel = UNOQ_V2_CONTROL;
    m.opcode = opcode;

    unoq_v2_encode(
        static_cast<uint8_t *>(tbuf.buf),
        N, &m, nullptr, 0);
}

void setup()
{
    control_frame(0);

    cfg.frequency = 1000000;
    cfg.operation = SPI_WORD_SET(8) | SPI_OP_MODE_SLAVE;
    cfg.slave = 0;

    int rc = device_is_ready(bus) ? 0 : device_init(bus);

    ready = rc == 0 && device_is_ready(bus);
}

void loop()
{
    if (!ready) {
        delay(1000);
        return;
    }

    while (true) {
        int rc = spi_transceive(
            bus, &cfg, &tset, &rset);

        if (rc != N) {
            control_frame(0xff);
            continue;
        }

        rc = unoq_v2_validate(
            static_cast<const uint8_t *>(rbuf.buf), N);

        if (rc != UNOQ_V2_OK) {
            control_frame(0xfe);
            continue;
        }

        // DMA completed and frame validated.
        // Reuse RX as TX without copying payload.
        void *tmp = tbuf.buf;
        tbuf.buf = rbuf.buf;
        rbuf.buf = tmp;
    }
}
