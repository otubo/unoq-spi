// SPDX-License-Identifier: GPL-2.0

#include <Arduino.h>
#include <Arduino_RouterBridge.h>
#include <zephyr/device.h>
#include <zephyr/drivers/spi.h>
#include "unoq_protocol.h"

#define SPI_PEER DT_COMPAT_GET_ANY_STATUS_OKAY(zephyr_spi_slave)

static const struct device *const bus =
    DEVICE_DT_GET(DT_BUS(SPI_PEER));

static uint8_t tx[UNOQ_FRAME_SIZE];
static uint8_t rx[UNOQ_FRAME_SIZE];

static struct spi_config cfg = {};
static struct spi_buf tbuf = {tx, sizeof(tx)};
static struct spi_buf rbuf = {rx, sizeof(rx)};
static struct spi_buf_set tset = {&tbuf, 1};
static struct spi_buf_set rset = {&rbuf, 1};

static bool ready = false;

static uint32_t valid_frames;
static uint32_t spi_errors;
static uint32_t short_frames;
static uint32_t crc_errors;
static uint32_t zero_returns;

static void error_response(uint8_t status)
{
    unoq_frame(tx, 0xff, 0);
    tx[8] = status;
    unoq_seal(tx);
}

static void dispatch()
{
    int status = unoq_validate(rx);

    if (status != UNOQ_OK) {
        if (status == UNOQ_ERR_CRC)
            crc_errors++;

        error_response(status);
        return;
    }

    valid_frames++;

    uint8_t op = rx[3];
    uint32_t seq = unoq_get32(rx + 4);

    unoq_frame(tx, op | UNOQ_RESPONSE, seq);
    tx[8] = UNOQ_OK;

    switch (op) {
    case UNOQ_NOP:
        break;

    case UNOQ_PING:
        memcpy(tx + 9, rx + 9, 5);
        break;

    case UNOQ_GET_VERSION:
        tx[9]  = 0;
        tx[10] = 1;
        tx[11] = 0;
        tx[12] = UNOQ_VERSION;
        break;

    case UNOQ_GET_CAPS:
        unoq_put32(tx + 9, 0x1f);
        break;

    case UNOQ_GET_STATS:
        switch (rx[8]) {
        case 0:
            unoq_put32(tx + 9, valid_frames);
            break;
        case 1:
            unoq_put32(tx + 9, spi_errors);
            break;
        case 2:
            unoq_put32(tx + 9, short_frames);
            break;
        case 3:
            unoq_put32(tx + 9, crc_errors);
            break;
        case 4:
            unoq_put32(tx + 9, zero_returns);
            break;
        default:
            tx[8] = UNOQ_ERR_ARG;
        }
        break;

    default:
        tx[8] = UNOQ_ERR_OPCODE;
        break;
    }

    unoq_seal(tx);
}

void setup()
{
    Serial.begin();

    cfg.frequency = 1000000;
    cfg.operation = SPI_WORD_SET(8) | SPI_OP_MODE_SLAVE;
    cfg.slave = 0;

    int rc = device_is_ready(bus) ? 0 : device_init(bus);

    ready = (rc == 0) && device_is_ready(bus);

    unoq_frame(tx, UNOQ_NOP | UNOQ_RESPONSE, 0);
    unoq_seal(tx);
}

void loop()
{
    if (!ready) {
        delay(1000);
        return;
    }

    while (true) {
        memset(rx, 0, sizeof(rx));

        int rc = spi_transceive(bus, &cfg, &tset, &rset);

        if (rc < 0) {
            spi_errors++;
            error_response(UNOQ_ERR_SPI);
            delay(5);
            continue;
        }

        if (rc == 0) {
            zero_returns++;
        } else if (rc != UNOQ_FRAME_SIZE) {
            short_frames++;
            error_response(UNOQ_ERR_SPI);
            delay(5);
            continue;
        }

        dispatch();
    }
}
