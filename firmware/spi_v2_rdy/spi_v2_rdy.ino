#include <zephyr/drivers/gpio.h>
// SPDX-License-Identifier: GPL-2.0

#include <Arduino.h>
#include <zephyr/device.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/drivers/crc.h>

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

static const struct device *const crc_dev =
    DEVICE_DT_GET(DT_NODELABEL(crc));

static int validate_hw(const uint8_t *p)
{
    struct crc_ctx ctx = {};
    ctx.type = CRC32_IEEE;
    ctx.polynomial = CRC32_IEEE_POLY;
    ctx.seed = CRC32_IEEE_INIT_VAL;
    ctx.reversed = CRC_FLAG_REVERSE_INPUT |
                   CRC_FLAG_REVERSE_OUTPUT;
    int rc = crc_begin(crc_dev, &ctx);
    if (!rc)
        rc = crc_update(crc_dev, &ctx, p, UNOQ_V2_CRC_OFFSET);
    if (!rc)
        rc = crc_finish(crc_dev, &ctx);
    if (rc)
        return rc;
    return unoq_v2_validate_crc(p, N, ctx.result);
}

static void control_frame(uint8_t opcode)
{
    struct unoq_v2_meta m = {};

    m.channel = UNOQ_V2_CONTROL;
    m.opcode = opcode;

    unoq_v2_encode(
        static_cast<uint8_t *>(tbuf.buf),
        N, &m, nullptr, 0);
}

static const struct gpio_dt_spec rdy_gpio =
    GPIO_DT_SPEC_GET_BY_IDX(DT_PATH(zephyr_user), control_gpios, 0);
static bool rdy_active = false;

void setup()
{
    control_frame(0);

    cfg.frequency = 1000000;
    cfg.operation = SPI_WORD_SET(8) | SPI_OP_MODE_SLAVE;
    cfg.slave = 0;

    int rc = device_is_ready(bus) ? 0 : device_init(bus);

    ready = rc == 0 && device_is_ready(bus) && device_is_ready(crc_dev);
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

        rc = validate_hw(
            static_cast<const uint8_t *>(rbuf.buf));

        if (rc != UNOQ_V2_OK) {
            control_frame(0xfe);
            continue;
        }

        // DMA completed and frame validated.
        // Reuse RX as TX without copying payload.
        void *tmp = tbuf.buf;
        const uint8_t *frame = (const uint8_t *)rbuf.buf;
        if (!rdy_active &&
            frame[3] == 0 &&
            frame[4] == 0x70 &&
            frame[6] == 4 &&
            frame[7] == 0 &&
            memcmp(frame + 20, "RDY1", 4) == 0) {
            if (gpio_pin_configure_dt(&rdy_gpio, GPIO_OUTPUT_INACTIVE) != 0) {
                control_frame(0xfd);
                return;
            }
            rdy_active = true;
        }
        if (rdy_active &&
            frame[3] == 0 &&
            frame[4] == 0x71 &&
            frame[6] == 4 &&
            frame[7] == 0 &&
            memcmp(frame + 20, "RDY0", 4) == 0) {
            if (gpio_pin_configure_dt(&rdy_gpio,
                                     GPIO_INPUT | GPIO_PULL_DOWN) != 0) {
                control_frame(0xfd);
                continue;
            }
            rdy_active = false;
        }
        tbuf.buf = rbuf.buf;
        rbuf.buf = tmp;
    }
}
