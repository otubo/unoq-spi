#define _DEFAULT_SOURCE

#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/spi/spidev.h>

#define DEVICE "/dev/spidev0.0"
#define FRAME_SIZE 16
#define SPI_SPEED 1000000
#define ITERATIONS 10

static void dump(const char *label, const uint8_t *buf)
{
    printf("%s:", label);

    for (int i = 0; i < FRAME_SIZE; i++)
        printf(" %02x", buf[i]);

    putchar('\n');
}

int main(void)
{
    uint8_t mode = SPI_MODE_0;
    uint8_t bits = 8;
    uint32_t speed = SPI_SPEED;

    uint8_t tx[FRAME_SIZE] = {0};
    uint8_t rx[FRAME_SIZE] = {0};
    uint8_t previous[FRAME_SIZE] = {0};

    int passed = 0;
    int failed = 0;

    int fd = open(DEVICE, O_RDWR);

    if (fd < 0) {
        perror("open");
        return EXIT_FAILURE;
    }

    if (ioctl(fd, SPI_IOC_WR_MODE, &mode) < 0 ||
        ioctl(fd, SPI_IOC_WR_BITS_PER_WORD, &bits) < 0 ||
        ioctl(fd, SPI_IOC_WR_MAX_SPEED_HZ, &speed) < 0) {
        perror("SPI configuration");
        close(fd);
        return EXIT_FAILURE;
    }

    printf("EDUARDUINO SPI probe\n");
    printf("Device: %s\n", DEVICE);
    printf("Speed: %u Hz\n\n", speed);

    for (int i = 0; i < ITERATIONS; i++) {
        memset(rx, 0, sizeof(rx));

        for (int j = 0; j < FRAME_SIZE; j++)
            tx[j] = (uint8_t)(i * FRAME_SIZE + j);

        struct spi_ioc_transfer tr = {
            .tx_buf = (uintptr_t)tx,
            .rx_buf = (uintptr_t)rx,
            .len = FRAME_SIZE,
            .speed_hz = speed,
            .bits_per_word = bits,
        };

        int ret = ioctl(fd, SPI_IOC_MESSAGE(1), &tr);

        if (ret != FRAME_SIZE) {
            if (ret < 0)
                perror("SPI transfer");
            else
                fprintf(stderr, "Short transfer: %d\n", ret);

            close(fd);
            return EXIT_FAILURE;
        }

        printf("=== Transfer %d ===\n", i);
        dump("TX", tx);
        dump("RX", rx);

        if (i > 0) {
            if (rx[0] == 0xA1 &&
                memcmp(rx + 1, previous,
                       FRAME_SIZE - 1) == 0) {
                puts("PASS");
                passed++;
            } else {
                puts("FAIL");
                failed++;
            }
        }

        memcpy(previous, tx, FRAME_SIZE);
        putchar('\n');

        usleep(100000);
    }

    printf("Results: %d passed, %d failed\n",
           passed, failed);

    close(fd);
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
