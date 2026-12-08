#define _GNU_SOURCE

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

#define DEVICE "/dev/spidev0.0"
#define FRAME_SIZE 16

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL +
           ts.tv_nsec;
}

static int compare(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a;
    uint64_t y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

static void pause_us(unsigned int us)
{
    if (!us)
        return;

    struct timespec ts = {
        .tv_sec = us / 1000000,
        .tv_nsec = (us % 1000000) * 1000L,
    };

    while (nanosleep(&ts, &ts) < 0 && errno == EINTR)
        ;
}

static void make_frame(uint8_t *buf, uint32_t seq)
{
    uint32_t x = seq + 1;

    for (int j = 0; j < 4; j++)
        buf[j] = (uint8_t)(seq >> (j * 8));

    for (int j = 4; j < FRAME_SIZE; j++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        buf[j] = (uint8_t)x;
    }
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
    unsigned int gap = strtoul(argv[2], NULL, 10);
    unsigned int n = strtoul(argv[3], NULL, 10);

    if (!speed || !n || n > 1000000)
        return 1;

    uint8_t mode = SPI_MODE_0;
    uint8_t bits = 8;

    uint8_t tx[FRAME_SIZE];
    uint8_t rx[FRAME_SIZE];
    uint8_t previous[FRAME_SIZE];

    uint64_t *lat = calloc(n, sizeof(*lat));
    if (!lat)
        return 1;

    int fd = open(DEVICE, O_RDWR);
    if (fd < 0) {
        perror("open");
        free(lat);
        return 1;
    }

    if (ioctl(fd, SPI_IOC_WR_MODE, &mode) < 0 ||
        ioctl(fd, SPI_IOC_WR_BITS_PER_WORD, &bits) < 0 ||
        ioctl(fd, SPI_IOC_WR_MAX_SPEED_HZ, &speed) < 0) {
        perror("SPI configuration");
        close(fd);
        free(lat);
        return 1;
    }

    unsigned int errors = 0;
    uint64_t total = 0;
    uint64_t start = 0;

    /* Transfer zero primes the pipeline. */
    for (unsigned int i = 0; i <= n; i++) {
        make_frame(tx, i);
        memset(rx, 0, sizeof(rx));

        struct spi_ioc_transfer tr = {
            .tx_buf = (uintptr_t)tx,
            .rx_buf = (uintptr_t)rx,
            .len = FRAME_SIZE,
            .speed_hz = speed,
            .bits_per_word = bits,
        };

        uint64_t t0 = now_ns();

        if (i == 1)
            start = t0;

        int ret = ioctl(fd, SPI_IOC_MESSAGE(1), &tr);

        uint64_t elapsed = now_ns() - t0;

        if (ret != FRAME_SIZE) {
            fprintf(stderr, "Transfer %u failed\n", i);
            if (ret < 0)
                perror("SPI ioctl");
            close(fd);
            free(lat);
            return 1;
        }

        if (i > 0) {
            lat[i - 1] = elapsed;
            total += elapsed;

            if (rx[0] != 0xA1 ||
                memcmp(rx + 1, previous, 15) != 0)
            {
                errors++;

                if (errors <= 5) {
                    printf("Mismatch at frame %u\\n", i);

                    printf("Expected: a1");
                    for (int j = 0; j < 15; j++)
                        printf(" %02x", previous[j]);

                    printf("\\nReceived:");
                    for (int j = 0; j < 16; j++)
                        printf(" %02x", rx[j]);

                    printf("\\n\\n");
                }
            }
        }

        memcpy(previous, tx, FRAME_SIZE);

        if (i < n)
            pause_us(gap);
    }

    double seconds = (now_ns() - start) / 1e9;

    qsort(lat, n, sizeof(*lat), compare);

    printf("Clock requested: %u Hz\n", speed);
    printf("Gap requested:   %u us\n", gap);
    printf("Transactions:    %u\n", n);
    printf("Passed:          %u\n", n - errors);
    printf("Failed:          %u\n", errors);
    printf("Error rate:      %.4f %%\n",
           100.0 * errors / n);

    printf("Latency avg:     %.2f us\n",
           (double)total / n / 1000);
    printf("Latency p50:     %.2f us\n",
           lat[(n - 1) * 50 / 100] / 1000.0);
    printf("Latency p95:     %.2f us\n",
           lat[(n - 1) * 95 / 100] / 1000.0);
    printf("Latency p99:     %.2f us\n",
           lat[(n - 1) * 99 / 100] / 1000.0);
    printf("Latency max:     %.2f us\n",
           lat[n - 1] / 1000.0);

    printf("Valid echo:      %.2f KiB/s\n",
           (n - errors) * 15.0 / seconds / 1024);
    printf("--------------------------------\n");

    close(fd);
    free(lat);

    return errors ? 2 : 0;
}
