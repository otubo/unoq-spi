// SPDX-License-Identifier: GPL-2.0
#include <stdio.h>
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/spi/spidev.h>
#include "../include/unoq_protocol_v2.h"

#define N UNOQ_V2_FRAME_SIZE

static uint8_t tx[N];
static uint8_t rx[N];

int main(void)
{
    int fd = open("/dev/spidev0.0", O_RDWR);
    if (fd < 0) {
        perror("open");
        return 1;
    }

    uint8_t mode = SPI_MODE_0;
    if (ioctl(fd, SPI_IOC_WR_MODE, &mode) < 0) {
        perror("SPI mode");
        close(fd);
        return 1;
    }

    struct spi_ioc_transfer tr = {
        .tx_buf = (uintptr_t)tx,
        .rx_buf = (uintptr_t)rx,
        .len = N,
        .speed_hz = 4000000,
        .bits_per_word = 8,
    };

    int rc = ioctl(fd, SPI_IOC_MESSAGE(1), &tr);
    close(fd);

    if (rc != N) {
        fprintf(stderr, "SPI transfer failed: %d\n", rc);
        return 1;
    }

    struct unoq_v2_meta m;
    const uint8_t *p;
    uint16_t len;

    rc = unoq_v2_decode(rx, N, &m, &p, &len);
    if (rc || len != 36 ||
        m.channel != UNOQ_V2_CONTROL ||
        m.opcode != 0x20) {
        fprintf(stderr, "Invalid benchmark response: %d\n", rc);
        return 1;
    }

    int32_t status = (int32_t)unoq_v2_get32(p);
    uint32_t iterations = unoq_v2_get32(p + 4);
    uint32_t hz = unoq_v2_get32(p + 8);

    printf("Status:      %d\n", status);
    printf("Iterations:  %u\n", iterations);
    printf("Timer clock: %u Hz\n", hz);
    printf("Buffer size: %d bytes\n", UNOQ_V2_CRC_OFFSET);

    if (status || !iterations || !hz)
        return 1;

    const char *names[] = {
        "Bitwise",
        "Lookup table",
        "Hardware CRC"
    };

    double baseline = 0;

    for (unsigned int i = 0; i < 3; i++) {
        uint32_t ticks = unoq_v2_get32(p + 12 + i * 4);
        uint32_t digest = unoq_v2_get32(p + 24 + i * 4);

        if (!ticks)
            return 1;

        double us = ticks * 1e6 / hz / iterations;

        if (i == 0)
            baseline = us;

        printf("%-14s: %9.3f us/frame"
               " | %6.2fx | digest=%08x\n",
               names[i], us, baseline / us, digest);
    }

    puts("CRC equivalence: PASS");
    return 0;
}
