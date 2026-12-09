#pragma once

#include <linux/gpio.h>
#include <poll.h>
#include <errno.h>

static int rdy_fd = -1;
static uint32_t rdy_events;

static int rdy_wait(void)
{
    struct pollfd p = {
        .fd = rdy_fd,
        .events = POLLIN
    };

    struct gpio_v2_line_event event;
    struct gpio_v2_line_values values = {
        .mask = 1
    };

    int rc;

    do {
        rc = poll(&p, 1, 2000);
    } while (rc < 0 && errno == EINTR);

    if (rc != 1)
        return -1;

    ssize_t n;

    do {
        n = read(rdy_fd, &event, sizeof(event));
    } while (n < 0 && errno == EINTR);

    if (n != sizeof(event))
        return -1;

    if (event.id != GPIO_V2_LINE_EVENT_RISING_EDGE ||
        event.line_seqno != ++rdy_events)
        return -1;

    if (ioctl(rdy_fd, GPIO_V2_LINE_GET_VALUES_IOCTL, &values) < 0)
        return -1;

    return (values.bits & 1) ? 0 : -1;
}

static void rdy_control(uint8_t *frame, uint8_t opcode,
                        const char *payload)
{
    memset(frame, 0, N);
    frame[0] = 0x55;
    frame[1] = 0x51;
    frame[2] = 2;
    frame[4] = opcode;

    if (payload) {
        unoq_v2_put16(frame + 6, 4);
        memcpy(frame + 20, payload, 4);
    }

    unoq_v2_put32(frame + N - 4, crc32(frame, N - 4));
}

static int rdy_control_transfer(uint8_t *tx, uint8_t *rx,
                                uint32_t speed)
{
    struct spi_ioc_transfer tr = {
        .tx_buf = (uintptr_t)tx,
        .rx_buf = (uintptr_t)rx,
        .len = N,
        .speed_hz = speed,
        .bits_per_word = 8
    };

    return ioctl(fd, SPI_IOC_MESSAGE(1), &tr) == N ? 0 : -1;
}

static int rdy_open(void)
{
    int chip = open("/dev/gpiochip1", O_RDONLY);
    if (chip < 0)
        return -1;

    struct gpiochip_info info = {0};

    if (ioctl(chip, GPIO_GET_CHIPINFO_IOCTL, &info) < 0 ||
        strcmp(info.label, "500000.pinctrl")) {
        close(chip);
        return -1;
    }

    struct gpio_v2_line_request req = {
        .offsets = {70},
        .num_lines = 1,
        .config.flags = GPIO_V2_LINE_FLAG_INPUT |
                        GPIO_V2_LINE_FLAG_EDGE_RISING |
                        GPIO_V2_LINE_FLAG_BIAS_PULL_DOWN
    };

    strcpy(req.consumer, "unoq-uart-rdy");

    int rc = ioctl(chip, GPIO_V2_GET_LINE_IOCTL, &req);
    close(chip);

    if (rc < 0)
        return -1;

    rdy_fd = req.fd;
    rdy_events = 0;

    return 0;
}

static int rdy_level(void)
{
    struct gpio_v2_line_values values = {.mask = 1};

    if (ioctl(rdy_fd, GPIO_V2_LINE_GET_VALUES_IOCTL, &values) < 0)
        return -1;

    return (values.bits & 1) ? 1 : 0;
}

static int rdy_recover(void)
{
    uint8_t tx[N], rx[N], expected[N];

    rdy_control(tx, 0x71, "RDY0");
    memcpy(expected, tx, N);

    if (rdy_control_transfer(tx, rx, 4000000))
        return -1;

    usleep(20000);

    if (rdy_level() != 0)
        return -1;

    rdy_control(tx, 0, NULL);

    if (rdy_control_transfer(tx, rx, 4000000))
        return -1;

    if (memcmp(rx, expected, N))
        return -1;

    puts("RDY RECOVERY: PASS");
    return 0;
}

static int rdy_start(void)
{
    if (rdy_open())
        return -1;

    usleep(20000);

    int level = rdy_level();

    if (level < 0)
        goto fail;

    if (level) {
        puts("Abandoned RDY session detected");

        if (rdy_recover())
            goto fail;

        close(rdy_fd);
        rdy_fd = -1;

        if (rdy_open())
            return -1;

        usleep(20000);

        if (rdy_level() != 0)
            goto fail;
    }

    struct pollfd p = {
        .fd = rdy_fd,
        .events = POLLIN
    };

    if (poll(&p, 1, 0) != 0)
        goto fail;

    uint8_t tx[N], rx[N];

    rdy_control(tx, 0x70, "RDY1");

    if (rdy_control_transfer(tx, rx, 4000000))
        goto fail;

    return 0;

fail:
    close(rdy_fd);
    rdy_fd = -1;
    return -1;
}

static int rdy_stop(void)
{
    uint8_t tx[N], rx[N], expected[N];
    int rc = -1;

    if (rdy_fd < 0)
        return -1;

    if (rdy_wait())
        goto done;

    rdy_control(tx, 0x71, "RDY0");
    memcpy(expected, tx, N);

    if (rdy_control_transfer(tx, rx, 24000000))
        goto done;

    struct pollfd p = {
        .fd = rdy_fd,
        .events = POLLIN
    };

    if (poll(&p, 1, 20) != 0)
        goto done;

    struct gpio_v2_line_values values = {.mask = 1};

    if (ioctl(rdy_fd, GPIO_V2_LINE_GET_VALUES_IOCTL, &values) < 0 ||
        (values.bits & 1))
        goto done;

    rdy_control(tx, 0, NULL);

    if (rdy_control_transfer(tx, rx, 4000000))
        goto done;

    if (memcmp(rx, expected, N))
        goto done;

    rc = 0;

done:
    close(rdy_fd);
    rdy_fd = -1;
    return rc;
}
