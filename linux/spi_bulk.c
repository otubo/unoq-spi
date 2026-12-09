#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <linux/spi/spidev.h>

#ifndef N
#define N 256
#endif

static uint32_t rng = 0x12345678;

static uint32_t random32(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

int main(int argc, char **argv)
{
    if (argc != 4) {
        fprintf(stderr,
            "Usage: %s <Hz> <gap_us> <iterations>\n",
            argv[0]);
        return 1;
    }

    uint32_t speed = strtoul(argv[1], NULL, 10);
    unsigned long gap = strtoul(argv[2], NULL, 10);
    unsigned long count = strtoul(argv[3], NULL, 10);

    uint8_t mode = SPI_MODE_0;
    uint8_t bits = 8;

    uint8_t tx[N], rx[N], previous[N];

    unsigned long passed = 0, failed = 0;

    int fd = open("/dev/spidev0.0", O_RDWR);

    if (fd < 0) {
        perror("open");
        return 1;
    }

    if (ioctl(fd, SPI_IOC_WR_MODE, &mode) < 0 ||
        ioctl(fd, SPI_IOC_WR_BITS_PER_WORD, &bits) < 0 ||
        ioctl(fd, SPI_IOC_WR_MAX_SPEED_HZ, &speed) < 0) {
        perror("configure");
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

    double start = now();

    for (unsigned long i = 0; i <= count; i++) {
        for (size_t j = 0; j < N; j++)
            tx[j] = random32() & 0xff;

        memset(rx, 0, N);

        int rc = ioctl(fd, SPI_IOC_MESSAGE(1), &tr);

        if (rc != N) {
            fprintf(stderr, "Transfer failure: %d\n", rc);
            failed++;
            break;
        }

        if (i > 0) {
            if (memcmp(rx, previous, N) == 0) {
                passed++;
            } else {
                failed++;

                for (size_t j = 0; j < N; j++) {
                    if (rx[j] != previous[j]) {
                        fprintf(stderr,
                            "Mismatch frame=%lu byte=%zu "
                            "expected=%02x received=%02x\n",
                            i, j, previous[j], rx[j]);
                        break;
                    }
                }

                break;
            }
        }

        memcpy(previous, tx, N);

        if (gap) {
            struct timespec req = {
                .tv_sec = gap / 1000000,
                .tv_nsec = (gap % 1000000) * 1000,
            };

            while (nanosleep(&req, &req) < 0 &&
                   errno == EINTR) {}
        }
    }

    double elapsed = now() - start;
    double bytes = (double)passed * N;

    printf("Frame size:  %d bytes\n", N);
    printf("Clock:       %u Hz (requested)\n", speed);
    printf("Gap:         %lu us (requested)\n", gap);
    printf("Passed:      %lu/%lu\n", passed, count);
    printf("Failed:      %lu\n", failed);
    printf("Elapsed:     %.3f s\n", elapsed);
    printf("Throughput:  %.2f KiB/s\n", bytes / elapsed / 1024);
    printf("Bitrate:     %.3f Mbps\n", bytes * 8 / elapsed / 1e6);

    close(fd);

    return failed || passed != count;
}
