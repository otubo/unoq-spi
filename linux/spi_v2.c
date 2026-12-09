// SPDX-License-Identifier: GPL-2.0

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <linux/spi/spidev.h>

#include "../include/unoq_protocol_v2.h"

#define N UNOQ_V2_FRAME_SIZE
#define PAYLOAD_SIZE 1500

static uint8_t tx[N];
static uint8_t rx[N];
static uint8_t previous[N];
static uint8_t data[PAYLOAD_SIZE];

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

int main(int argc, char **argv)
{
    if (argc != 5) {
        fprintf(stderr,
            "Usage: %s <spidev> <Hz> <gap-us> <frames>\n",
            argv[0]);
        return 1;
    }

    uint32_t speed = strtoul(argv[2], NULL, 0);
    unsigned int gap = strtoul(argv[3], NULL, 0);
    unsigned int count = strtoul(argv[4], NULL, 0);

    if (!speed || !count || count > 10000000U)
        return 1;

    int fd = open(argv[1], O_RDWR);

    if (fd < 0) {
        perror("open");
        return 1;
    }

    uint8_t mode = SPI_MODE_0;
    uint8_t bits = 8;

    if (ioctl(fd, SPI_IOC_WR_MODE, &mode) < 0 ||
        ioctl(fd, SPI_IOC_WR_BITS_PER_WORD, &bits) < 0 ||
        ioctl(fd, SPI_IOC_WR_MAX_SPEED_HZ, &speed) < 0) {
        perror("SPI configuration");
        close(fd);
        return 1;
    }

    struct spi_ioc_transfer tr = {
        .tx_buf = (uintptr_t)tx,
        .rx_buf = (uintptr_t)rx,
        .len = N,
        .speed_hz = speed,
        .bits_per_word = 8,
    };

    unsigned int passed = 0;
    unsigned int failed = 0;
    unsigned int crc_errors = 0;
    unsigned int transport_errors = 0;

    double start = now();

    for (unsigned int i = 0; i <= count; i++) {
        struct unoq_v2_meta m = {
            .channel = UNOQ_V2_NETWORK,
            .opcode = 1,
            .seq = i + 1,
        };

        uint32_t state = i + 1;

        for (unsigned int j = 0; j < sizeof(data); j++) {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            data[j] = (uint8_t)state;
        }

        if (unoq_v2_encode(
                tx, N, &m, data, sizeof(data))) {
            close(fd);
            return 1;
        }

        int rc = ioctl(fd, SPI_IOC_MESSAGE(1), &tr);

        if (rc != N) {
            fprintf(stderr, "SPI transfer failed: %d\n", rc);
            transport_errors++;
            break;
        }

        if (i > 0) {
            int valid = unoq_v2_validate(rx, N);

            if (valid == UNOQ_V2_ERR_CRC)
                crc_errors++;

            if (valid == UNOQ_V2_OK &&
                memcmp(rx, previous, N) == 0) {
                passed++;
            } else {
                failed++;

                if (failed <= 5)
                    fprintf(stderr,
                        "Frame %u mismatch: validation=%d seq=%u\n",
                        i, valid, unoq_v2_get32(rx + 8));
            }
        }

        memcpy(previous, tx, N);

        if (gap) {
            struct timespec delay = {
                .tv_sec = gap / 1000000,
                .tv_nsec = (gap % 1000000) * 1000L,
            };

            while (nanosleep(&delay, &delay) < 0 &&
                   errno == EINTR)
                ;
        }
    }

    double elapsed = now() - start;

    printf("Frame size:       %d bytes\n", N);
    printf("Payload size:     %d bytes\n", PAYLOAD_SIZE);
    printf("SPI clock:        %u Hz (requested)\n", speed);
    printf("Gap:              %u us\n", gap);
    printf("Passed:           %u/%u\n", passed, count);
    printf("Failed:           %u\n", failed);
    printf("CRC errors:       %u\n", crc_errors);
    printf("Transport errors: %u\n", transport_errors);
    printf("Elapsed:          %.3f s\n", elapsed);
    printf("Payload bitrate:  %.3f Mbps\n",
        passed * (double)PAYLOAD_SIZE * 8 / elapsed / 1e6);

    close(fd);

    return passed != count || failed || transport_errors;
}
