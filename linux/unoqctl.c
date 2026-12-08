// SPDX-License-Identifier: GPL-2.0

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <inttypes.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <sys/ioctl.h>
#include <linux/spi/spidev.h>

#include "../include/unoq_protocol.h"

#define DEVICE "/dev/spidev0.0"
#define SPEED 4000000
#define GAP_NS 100000

static int fd;
static uint32_t sequence;

static void gap(void)
{
    struct timespec ts = {0, GAP_NS};

    while (nanosleep(&ts, &ts) < 0 && errno == EINTR)
        ;
}

static int transfer(uint8_t *tx, uint8_t *rx)
{
    struct spi_ioc_transfer tr = {
        .tx_buf = (uintptr_t)tx,
        .rx_buf = (uintptr_t)rx,
        .len = UNOQ_FRAME_SIZE,
        .speed_hz = SPEED,
        .bits_per_word = 8,
    };

    memset(rx, 0, UNOQ_FRAME_SIZE);

    int rc = ioctl(fd, SPI_IOC_MESSAGE(1), &tr);

    if (rc < 0) {
        perror("SPI transfer");
        return -1;
    }

    if (rc != UNOQ_FRAME_SIZE) {
        fprintf(stderr, "Short SPI transfer: %d\n", rc);
        return -1;
    }

    gap();

    return 0;
}

static int command(uint8_t op, const uint8_t *payload,
                   uint8_t *response, bool corrupt)
{
    uint8_t tx[UNOQ_FRAME_SIZE];
    uint8_t discarded[UNOQ_FRAME_SIZE];
    uint32_t seq = ++sequence;

    unoq_frame(tx, op, seq);

    if (payload)
        memcpy(tx + 8, payload, 6);

    unoq_seal(tx);

    if (corrupt)
        tx[14] ^= 1;

    if (transfer(tx, discarded))
        return -1;

    unoq_frame(tx, UNOQ_NOP, ++sequence);
    unoq_seal(tx);

    if (transfer(tx, response))
        return -1;

    int status = unoq_validate(response);

    if (status != UNOQ_OK) {
        fprintf(stderr, "Invalid response: %d\n", status);
        goto fail;
    }

    if (corrupt) {
        if (response[3] == 0xff &&
            unoq_get32(response + 4) == 0 &&
            response[8] == UNOQ_ERR_CRC)
            return 0;

        goto fail;
    }

    if (response[3] != (op | UNOQ_RESPONSE) ||
        unoq_get32(response + 4) != seq ||
        response[8] != UNOQ_OK)
        goto fail;

    return 0;

fail:
    fprintf(stderr, "Response mismatch: ");

    for (int i = 0; i < UNOQ_FRAME_SIZE; i++)
        fprintf(stderr, "%02x ", response[i]);

    fprintf(stderr, "\n");
    return -1;
}

static int ping(void)
{
    uint8_t payload[6] = {0, 0xde, 0xad, 0xbe, 0xef, 0x42};
    uint8_t rx[UNOQ_FRAME_SIZE];

    if (command(UNOQ_PING, payload, rx, false))
        return -1;

    return memcmp(payload + 1, rx + 9, 5) ? -1 : 0;
}

static int version(void)
{
    uint8_t rx[UNOQ_FRAME_SIZE];

    if (command(UNOQ_GET_VERSION, NULL, rx, false))
        return -1;

    printf("Firmware: %u.%u.%u\n", rx[9], rx[10], rx[11]);
    printf("Protocol: %u\n", rx[12]);

    return 0;
}

static int capabilities(void)
{
    uint8_t rx[UNOQ_FRAME_SIZE];

    if (command(UNOQ_GET_CAPS, NULL, rx, false))
        return -1;

    printf("Capabilities: 0x%08" PRIx32 "\n",
           unoq_get32(rx + 9));

    return 0;
}

static int stats(void)
{
    const char *names[] = {
        "Valid frames",
        "SPI errors",
        "Short frames",
        "CRC errors",
        "Zero returns",
    };

    for (unsigned int i = 0; i < 5; i++) {
        uint8_t payload[6] = {0};
        uint8_t rx[UNOQ_FRAME_SIZE];

        payload[0] = i;

        if (command(UNOQ_GET_STATS, payload, rx, false))
            return -1;

        printf("%-16s %" PRIu32 "\n",
               names[i], unoq_get32(rx + 9));
    }

    return 0;
}

static int bad_crc(void)
{
    uint8_t rx[UNOQ_FRAME_SIZE];

    if (command(UNOQ_PING, NULL, rx, true))
        return -1;

    puts("CRC error injection: PASS");

    return 0;
}

static int stress(unsigned long count)
{
    unsigned long passed = 0;

    for (unsigned long i = 0; i < count; i++) {
        if (!ping())
            passed++;
    }

    printf("Passed: %lu/%lu\n", passed, count);
    printf("Failed: %lu\n", count - passed);

    return passed == count ? 0 : -1;
}


static int gpio_command(uint8_t op, uint8_t arg,
                        uint8_t value)
{
    uint8_t payload[6] = {7, arg, value};
    uint8_t rx[UNOQ_FRAME_SIZE];

    if (command(op, payload, rx, false))
        return -1;

    printf("D7: value=%u direction=%s\n",
           rx[9], rx[10] ? "output" : "input");

    return 0;
}

int main(int argc, char **argv)
{
    uint8_t mode = SPI_MODE_0;
    uint8_t bits = 8;
    uint32_t speed = SPEED;
    int rc = -1;

    if (argc < 2) {
        fprintf(stderr,
            "Usage: %s ping|version|caps|stats|bad-crc|stress|gpio-get|gpio-in|gpio-out|gpio-set\n",
            argv[0]);
        return 1;
    }

    fd = open(DEVICE, O_RDWR);

    if (fd < 0) {
        perror(DEVICE);
        return 1;
    }

    if (ioctl(fd, SPI_IOC_WR_MODE, &mode) < 0 ||
        ioctl(fd, SPI_IOC_WR_BITS_PER_WORD, &bits) < 0 ||
        ioctl(fd, SPI_IOC_WR_MAX_SPEED_HZ, &speed) < 0) {
        perror("SPI configuration");
        close(fd);
        return 1;
    }

    if (!strcmp(argv[1], "ping")) {
        rc = ping();
        puts(rc ? "PING: FAIL" : "PING: PASS");
    } else if (!strcmp(argv[1], "version")) {
        rc = version();
    } else if (!strcmp(argv[1], "caps")) {
        rc = capabilities();
    } else if (!strcmp(argv[1], "stats")) {
        rc = stats();
    } else if (!strcmp(argv[1], "bad-crc")) {
        rc = bad_crc();
    } else if (!strcmp(argv[1], "gpio-get")) {
        rc = gpio_command(UNOQ_GPIO_GET, 0, 0);
    } else if (!strcmp(argv[1], "gpio-in")) {
        rc = gpio_command(UNOQ_GPIO_DIR, 0, 0);
    } else if (argc == 3 &&
               (!strcmp(argv[2], "0") ||
                !strcmp(argv[2], "1"))) {
        uint8_t value = argv[2][0] - '0';

        if (!strcmp(argv[1], "gpio-out"))
            rc = gpio_command(UNOQ_GPIO_DIR, 1, value);
        else if (!strcmp(argv[1], "gpio-set"))
            rc = gpio_command(UNOQ_GPIO_SET, value, 0);
    } else if (!strcmp(argv[1], "stress")) {
        rc = stress(10000);
    } else {
        fprintf(stderr, "Unknown command\n");
    }

    close(fd);

    return rc ? 1 : 0;
}
