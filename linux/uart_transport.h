#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/spi/spidev.h>
#include "../include/unoq_protocol_v2.h"

#define N UNOQ_V2_FRAME_SIZE
#define CHUNK 256

static int fd;
static uint32_t seq = 1;
static unsigned int transactions;
static unsigned int retries;

static uint32_t crc32(const uint8_t *p, size_t len)
{
    uint32_t crc = 0xffffffffu;

    while (len--) {
        crc ^= *p++;
        for (int b = 0; b < 8; b++)
            crc = (crc >> 1) ^
                ((crc & 1) ? 0xedb88320u : 0);
    }

    return crc ^ 0xffffffffu;
}

#ifdef UNOQ_UART_RDY
#include "uart_rdy.h"
#endif

static int exchange(const uint8_t *data, size_t len,
                    uint8_t *received)
{
    uint8_t tx[N] = {0};
    uint8_t rx[N] = {0};

    if (len > CHUNK)
        return -1;

    tx[0] = 0x55;
    tx[1] = 0x51;
    tx[2] = 2;
    tx[3] = 0;
    tx[4] = 0x76;

    unoq_v2_put16(tx + 6, len);
    unoq_v2_put32(tx + 8, seq);

    if (len)
        memcpy(tx + 20, data, len);

    unoq_v2_put32(tx + N - 4, crc32(tx, N - 4));

    if (unoq_v2_validate(tx, N))
        return -1;

    struct spi_ioc_transfer tr = {
        .tx_buf = (uintptr_t)tx,
        .rx_buf = (uintptr_t)rx,
        .len = N,
        .speed_hz = 4000000,
        .bits_per_word = 8
    };

    for (int attempt = 0; attempt < 10; attempt++) {
#ifdef UNOQ_UART_RDY
        tr.speed_hz = 24000000;

        if (rdy_wait()) {
            fputs("RDY synchronization failure\n", stderr);
            return -1;
        }
#else
        usleep(10000);
#endif

        if (ioctl(fd, SPI_IOC_MESSAGE(1), &tr) != N) {
            perror("SPI transfer");
            return -1;
        }

        transactions++;

        if (unoq_v2_validate(rx, N) ||
            rx[3] != 0 || rx[4] != 0x77 ||
            unoq_v2_get32(rx + 20) != seq) {
            retries++;
            continue;
        }

        uint16_t plen = unoq_v2_get16(rx + 6);

        if (plen < 12 || plen > 12 + CHUNK)
            return -1;

        int32_t status =
            (int32_t)unoq_v2_get32(rx + 24);

        uint32_t dropped =
            unoq_v2_get32(rx + 28);

        if (status || dropped) {
            fprintf(stderr,
                "UART seq=%u status=%d dropped=%u\n",
                seq, status, dropped);
            return -1;
        }

        size_t count = plen - 12;
        memcpy(received, rx + 32, count);

#ifdef UNOQ_UART_RDY
        if (len)
            usleep(3000);
#endif

        seq++;
        return (int)count;
    }

    fprintf(stderr, "No valid response for seq=%u\n", seq);
    return -1;
}
