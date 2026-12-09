#include <errno.h>
#include <fcntl.h>
#include <linux/gpio.h>
#include <linux/spi/spidev.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <time.h>
#include "../include/unoq_protocol_v2.h"

#define N 1536
static uint32_t speed_hz = 4000000;

static uint8_t tx[N], rx[N], previous[N];

static void fail(const char *msg)
{
    perror(msg);
    exit(EXIT_FAILURE);
}

static void check(int condition, const char *msg)
{
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", msg);
        exit(EXIT_FAILURE);
    }
}

static void put32(uint8_t *p, uint32_t v)
{
    for (unsigned int i = 0; i < 4; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

static void seal(void)
{
    put32(tx + N - 4, unoq_v2_crc32(tx, N - 4));
}

static void exchange(int fd)
{
    struct spi_ioc_transfer tr = {
        .tx_buf = (uintptr_t)tx,
        .rx_buf = (uintptr_t)rx,
        .len = N,
        .speed_hz = speed_hz,
        .bits_per_word = 8,
    };

    memset(rx, 0, N);
    int ret = ioctl(fd, SPI_IOC_MESSAGE(1), &tr);
    if (ret < 0)
        fail("SPI transfer");
    check(ret == N, "Short SPI transfer");
}

static void wait_ready(int fd, uint32_t expected)
{
    struct pollfd p = { .fd = fd, .events = POLLIN };
    struct gpio_v2_line_event event;
    struct gpio_v2_line_values values = { .mask = 1 };

    int ret = poll(&p, 1, 2000);
    if (ret < 0)
        fail("RDY poll");

    check(ret == 1 && (p.revents & POLLIN), "RDY timeout");

    check(read(fd, &event, sizeof(event)) == sizeof(event),
          "GPIO event read");
    check(event.id == GPIO_V2_LINE_EVENT_RISING_EDGE,
          "Unexpected GPIO edge");
    check(event.offset == 70, "Unexpected GPIO offset");
    check(event.line_seqno == expected, "GPIO event sequence mismatch");

    if (ioctl(fd, GPIO_V2_LINE_GET_VALUES_IOCTL, &values) < 0)
        fail("GPIO get values");

    check(values.bits & 1, "RDY not asserted");
}

static void inject_stall(uint32_t frame, const char *phase)
{
    struct timespec delay = {
        .tv_sec = 0,
        .tv_nsec = 100000000,
    };

    printf("INJECT: frame=%u phase=%s delay=100ms\n",
           frame, phase);
    fflush(stdout);

    while (nanosleep(&delay, &delay) < 0) {
        if (errno != EINTR)
            fail("Injected delay");
    }
}

static void inject_crash(const char *phase)
{
    printf("INJECT: SIGKILL phase=%s\n", phase);
    fflush(stdout);
    raise(SIGKILL);
    _exit(127);
}

static void control_payload(uint8_t opcode, const char *payload)
{
    memset(tx, 0, N);
    tx[0] = 0x55;
    tx[1] = 0x51;
    tx[2] = 2;
    tx[4] = opcode;
    tx[6] = 4;
    memcpy(tx + 20, payload, 4);
    seal();
}

static void recover_session(int spi, int gpio)
{
    struct gpio_v2_line_values values = { .mask = 1 };
    struct pollfd p = { .fd = gpio, .events = POLLIN };

    puts("=== RECOVER ABANDONED RDY SESSION ===");

    if (ioctl(gpio, GPIO_V2_LINE_GET_VALUES_IOCTL, &values) < 0)
        fail("Recovery GPIO state");

    if (!(values.bits & 1))
        wait_ready(gpio, 1);

    int ret = poll(&p, 1, 0);
    check(ret >= 0, "Recovery event poll");

    if (ret == 1) {
        struct gpio_v2_line_event event;
        check(p.revents & POLLIN, "Recovery event flags");
        check(read(gpio, &event, sizeof(event)) == sizeof(event),
              "Recovery event read");
        check(event.id == GPIO_V2_LINE_EVENT_RISING_EDGE &&
              event.offset == 70, "Invalid recovery event");
    }

    if (ioctl(gpio, GPIO_V2_LINE_GET_VALUES_IOCTL, &values) < 0)
        fail("Recovery READY check");

    check(values.bits & 1, "No armed RDY transaction");
    puts("Orphaned READY state: CONFIRMED");

    speed_hz = 4000000;
    control_payload(0x71, "RDY0");
    exchange(spi);
    memcpy(previous, tx, N);

    check(poll(&p, 1, 20) == 0,
          "Unexpected RDY event during recovery");

    if (ioctl(gpio, GPIO_V2_LINE_GET_VALUES_IOCTL, &values) < 0)
        fail("Recovery disabled state");

    check(!(values.bits & 1), "RDY still asserted");

    control_payload(0, "PING");
    exchange(spi);

    check(memcmp(rx, previous, N) == 0,
          "Recovery DISABLE_RDY echo mismatch");
    check(poll(&p, 1, 20) == 0,
          "Unexpected legacy mode event");

    puts("Recovery DISABLE_RDY echo: PASS");
    puts("RDY CRASH RECOVERY: PASS");
}

int main(int argc, char **argv)
{
    check(argc == 3, "Usage: spi_v2_rdy_test <Hz> <frames>");
    char *end;
    errno = 0;
    unsigned long hz = strtoul(argv[1], &end, 10);
    check(!errno && *end == 0 && hz >= 1000000 &&
          hz <= 24000000, "Invalid SPI frequency");
    errno = 0;
    unsigned long count = strtoul(argv[2], &end, 10);
    check(!errno && *end == 0 && count > 0 &&
          count <= 1000000, "Invalid frame count");
    uint32_t frames = (uint32_t)count;
    struct timespec start, finish;
    const int stall_test = getenv("UNOQ_RDY_STALL_TEST") != NULL;
    unsigned int stalls = 0;
    const int internal_crc_test =
        getenv("UNOQ_RDY_INTERNAL_CRC_TEST") != NULL;
    const int crc_test =
        getenv("UNOQ_RDY_CRC_TEST") != NULL || internal_crc_test;
    unsigned int faults = 0;
    int chip = open("/dev/gpiochip1", O_RDONLY);
    if (chip < 0)
        fail("GPIO chip");

    struct gpiochip_info info = {0};
    if (ioctl(chip, GPIO_GET_CHIPINFO_IOCTL, &info) < 0)
        fail("GPIO chip info");
    check(strcmp(info.label, "500000.pinctrl") == 0,
          "Unexpected GPIO controller");

    struct gpio_v2_line_request req = {
        .offsets = {70},
        .num_lines = 1,
        .consumer = "unoq-spi-rdy",
        .config.flags = GPIO_V2_LINE_FLAG_INPUT |
                        GPIO_V2_LINE_FLAG_EDGE_RISING |
                        GPIO_V2_LINE_FLAG_BIAS_PULL_DOWN,
    };

    if (ioctl(chip, GPIO_V2_GET_LINE_IOCTL, &req) < 0)
        fail("GPIO request");

    struct gpio_v2_line_values values = { .mask = 1 };
    if (ioctl(req.fd, GPIO_V2_LINE_GET_VALUES_IOCTL, &values) < 0)
        fail("GPIO initial state");


    int spi = open("/dev/spidev0.0", O_RDWR);
    if (spi < 0)
        fail("SPI open");

    uint8_t mode = SPI_MODE_0;
    uint8_t bits = 8;
    if (ioctl(spi, SPI_IOC_WR_MODE, &mode) < 0 ||
        ioctl(spi, SPI_IOC_WR_BITS_PER_WORD, &bits) < 0)
        fail("SPI configuration");
    if (getenv("UNOQ_RDY_RECOVER")) {
        recover_session(spi, req.fd);
        close(spi);
        close(req.fd);
        close(chip);
        return EXIT_SUCCESS;
    }

    check(!(values.bits & 1),
          "RDY already active; explicit recovery required");

    const char *crash = getenv("UNOQ_RDY_CRASH_TEST");


    tx[0] = 0x55;
    tx[1] = 0x51;
    tx[2] = 2;
    tx[3] = 0;
    tx[4] = 0x70;
    tx[6] = 4;
    memcpy(tx + 20, "RDY1", 4);
    seal();

    puts("=== ENABLE_RDY ===");
    fflush(stdout);
    exchange(spi);
    memcpy(previous, tx, N);
    speed_hz = (uint32_t)hz;

    if (getenv("UNOQ_RDY_SHORT_TEST")) {
        const char *length = getenv("UNOQ_RDY_SHORT_LEN");
        unsigned long short_len = N / 2;

        if (length) {
            char *tail;
            errno = 0;
            short_len = strtoul(length, &tail, 10);
            check(!errno && *tail == 0 &&
                  short_len > 0 && short_len < N,
                  "Invalid short transfer length");
        }

        wait_ready(req.fd, 1);

        struct spi_ioc_transfer tr = {
            .tx_buf = (uintptr_t)tx,
            .rx_buf = (uintptr_t)rx,
            .len = short_len,
            .speed_hz = speed_hz,
            .bits_per_word = 8,
        };

        puts("=== SHORT TRANSFER INJECTION ===");
        printf("Expected frame size: %u\n", N);
        printf("Injected transfer size: %u\n", tr.len);
        fflush(stdout);

        memset(rx, 0, N);
        int rc = ioctl(spi, SPI_IOC_MESSAGE(1), &tr);

        if (rc < 0)
            fail("Short SPI transfer");

        printf("SPI ioctl returned: %d\n", rc);
        check(rc == (int)short_len, "Unexpected short transfer size");
        check(memcmp(rx, previous, short_len) == 0,
              "Short transfer echo mismatch");

        struct pollfd observe = {
            .fd = req.fd,
            .events = POLLIN,
        };

        rc = poll(&observe, 1, 500);
        check(rc >= 0, "RDY observation poll");

        printf("New RDY event within 500ms: %s\n",
               rc == 1 ? "yes" : "no");

        if (ioctl(req.fd, GPIO_V2_LINE_GET_VALUES_IOCTL,
                  &values) < 0)
            fail("RDY observation");

        printf("RDY level: %s\n",
               values.bits & 1 ? "HIGH" : "LOW");

        if (rc == 0 && (values.bits & 1))
            puts("OBSERVED: DMA transaction remains armed");
        else
            puts("OBSERVED: different recovery behavior");

        if (getenv("UNOQ_RDY_SHORT_RECOVERY")) {
            check(rc == 1, "DMA recovery did not rearm SPI");
            uint32_t next_event = 2;
            wait_ready(req.fd, next_event++);

            if (getenv("UNOQ_RDY_ABORT_STORM")) {
                static const unsigned int lengths[] = {
                    1535, 1, 1534, 2, 1024, 4, 768,
                    8, 512, 16, 256, 32, 128, 64
                };

                uint8_t expected[N];
                memset(tx, 0, N);
                tx[0] = 0x55;
                tx[1] = 0x51;
                tx[2] = 2;
                tx[4] = 0xff;
                seal();
                memcpy(expected, tx, N);

                for (unsigned int i = 0; i < 140; i++) {
                    unsigned int len = lengths[i % 14];
                    control_payload(0, "PING");
                    tr.len = len;
                    memset(rx, 0, N);

                    int result = ioctl(spi, SPI_IOC_MESSAGE(1), &tr);
                    if (result < 0)
                        fail("Abort storm SPI");

                    check(result == (int)len,
                          "Abort storm transfer size");
                    check(memcmp(rx, expected, len) == 0,
                          "Abort storm response prefix");

                    wait_ready(req.fd, next_event++);

                    printf("ABORT STORM: %u/140 len=%u PASS\n",
                           i + 1, len);
                    fflush(stdout);
                }

                puts("CONSECUTIVE DMA ABORTS: PASS");
            }

            control_payload(0, "PING");
            exchange(spi);

            check(unoq_v2_validate(rx, N) == UNOQ_V2_OK,
                  "Invalid DMA error response CRC");
            check(rx[3] == 0 && rx[4] == 0xff &&
                  rx[6] == 0 && rx[7] == 0,
                  "Expected DMA abort response");

            puts("DMA abort response: PASS");
            memcpy(previous, tx, N);

            wait_ready(req.fd, next_event++);
            control_payload(0x71, "RDY0");
            exchange(spi);

            check(memcmp(rx, previous, N) == 0,
                  "Post-abort PING echo mismatch");
            memcpy(previous, tx, N);

            check(poll(&observe, 1, 20) == 0,
                  "Unexpected RDY after disable");

            if (ioctl(req.fd, GPIO_V2_LINE_GET_VALUES_IOCTL,
                      &values) < 0)
                fail("Post-abort GPIO state");

            check(!(values.bits & 1), "RDY still asserted");

            speed_hz = 4000000;
            control_payload(0, "PING");
            exchange(spi);

            check(memcmp(rx, previous, N) == 0,
                  "Post-abort DISABLE_RDY echo mismatch");

            puts("Post-abort session teardown: PASS");
            puts("SHORT TRANSFER RECOVERY: PASS");
        }

        puts("SHORT TRANSFER OBSERVATION COMPLETE");

        close(spi);
        close(req.fd);
        close(chip);
        return EXIT_SUCCESS;
    }

    printf("SPI clock: %u Hz (requested)\n", speed_hz);
    printf("Frames: %u\n", frames);
    check(clock_gettime(CLOCK_MONOTONIC, &start) == 0,
          "Start clock");
    for (uint32_t i = 0; i <= frames; i++) {
        if (stall_test && i % 997 == 0) {
            inject_stall(i, "before-event");
            stalls++;
        }

        wait_ready(req.fd, i + 1 + faults);
        if (crash && i == 10 &&
            strcmp(crash, "before-transfer") == 0)
            inject_crash(crash);


        if (stall_test && i % 997 == 499) {
            inject_stall(i, "before-transfer");
            stalls++;
        }

        memset(tx, 0, N);
        tx[0] = 0x55;
        tx[1] = 0x51;
        tx[2] = 2;
        tx[3] = 2;
        tx[6] = 1500 & 255;
        tx[7] = 1500 >> 8;
        put32(tx + 8, i + 1);

        for (unsigned int j = 0; j < 1500; j++)
            tx[20 + j] = (uint8_t)(i * 31 + j);

        seal();

        int injected = crc_test && i % 997 == 10;

        if (injected) {
            uint8_t saved[N];
            const char *fault;

            memcpy(saved, tx, N);

            if (internal_crc_test) {
                if (faults % 2 == 0) {
                    fault = "dma-reload-failure";
                    control_payload(0x73, "FAIL");
                } else {
                    fault = "dma-completion-lost";
                    control_payload(0x74, "DROP");
                }
            } else switch (faults % 5) {
            case 0:
                fault = "magic";
                tx[0] ^= 1;
                break;
            case 1:
                fault = "payload";
                tx[20] ^= 1;
                break;
            case 2:
                fault = "padding";
                tx[1520] ^= 1;
                break;
            case 3:
                fault = "crc32";
                tx[N - 1] ^= 1;
                break;
            default:
                fault = "invalid-disable";
                control_payload(0x71, "RDY0");
                tx[N - 1] ^= 1;
                break;
            }

            printf("INJECT: frame=%u fault=%s\n", i, fault);
            fflush(stdout);

            exchange(spi);
            check(memcmp(rx, previous, N) == 0,
                  "Previous echo before corrupted frame");

            memcpy(tx, saved, N);
            faults++;

            wait_ready(req.fd, i + 1 + faults);
        }

        exchange(spi);

        if (crash && i == 10 &&
            strcmp(crash, "after-transfer") == 0)
            inject_crash(crash);

        if (injected) {
            check(unoq_v2_validate(rx, N) == UNOQ_V2_OK,
                  "Invalid error response CRC");
            check(rx[3] == 0 && rx[4] == 0xfe &&
                  rx[6] == 0 && rx[7] == 0,
                  "Expected CRC rejection response");
            if (internal_crc_test)
                puts("Internal CRC failure recovered: PASS");
            else
                puts("Corrupted frame rejected: PASS");
        } else if (memcmp(rx, previous, N) != 0) {
            fprintf(stderr, "FAIL: echo mismatch at frame %u\n", i);
            return EXIT_FAILURE;
        }

        memcpy(previous, tx, N);

        if (i == 0)
            puts("ENABLE_RDY echo: PASS");
    }

    check(clock_gettime(CLOCK_MONOTONIC, &finish) == 0,
          "Finish clock");
    double elapsed = (finish.tv_sec - start.tv_sec) +
                     (finish.tv_nsec - start.tv_nsec) / 1e9;
    printf("Elapsed: %.6f s\n", elapsed);
    printf("Payload bitrate: %.3f Mbps\n",
           frames * 1500.0 * 8 / elapsed / 1e6);
    printf("Mean transaction time: %.3f us\n",
           elapsed * 1e6 / (frames + 1 + faults));
    printf("RDY events: %u\n", frames + 1 + faults);
    printf("Payload frames verified: %u/%u\n", frames, frames);
    puts("=== DISABLE_RDY ===");
    wait_ready(req.fd, frames + 2 + faults);
    memset(tx, 0, N);
    tx[0] = 0x55;
    tx[1] = 0x51;
    tx[2] = 2;
    tx[4] = 0x71;
    tx[6] = 4;
    memcpy(tx + 20, "RDY0", 4);
    seal();
    exchange(spi);
    check(memcmp(rx, previous, N) == 0,
          "Final payload echo mismatch");
    memcpy(previous, tx, N);
    struct pollfd idle = {
        .fd = req.fd,
        .events = POLLIN,
    };
    check(poll(&idle, 1, 20) == 0,
          "Unexpected RDY event after disable");
    if (ioctl(req.fd, GPIO_V2_LINE_GET_VALUES_IOCTL, &values) < 0)
        fail("GPIO disabled state");
    check(!(values.bits & 1), "RDY still asserted");
    speed_hz = 4000000;
    memset(tx, 0, N);
    tx[0] = 0x55;
    tx[1] = 0x51;
    tx[2] = 2;
    tx[6] = 4;
    memcpy(tx + 20, "PING", 4);
    seal();
    exchange(spi);
    check(memcmp(rx, previous, N) == 0,
          "DISABLE_RDY echo mismatch");
    check(poll(&idle, 1, 20) == 0,
          "Unexpected RDY event in legacy mode");
    puts("DISABLE_RDY echo: PASS");
    puts("Legacy mode: PASS");
    puts("RDY session closed: PASS");

    if (getenv("UNOQ_RDY_MCU_STRESS_TEST")) {
        puts("=== MCU STRESS STATISTICS ===");
        memcpy(previous, tx, N);
        control_payload(0x72, "LOAD");
        exchange(spi);
        check(memcmp(rx, previous, N) == 0,
              "Legacy PING echo mismatch");
        check(poll(&idle, 1, 20) == 0,
              "Unexpected RDY during LOAD query");
        control_payload(0, "PING");
        exchange(spi);
        check(unoq_v2_validate(rx, N) == UNOQ_V2_OK,
              "Invalid MCU statistics CRC");
        check(rx[3] == 0 && rx[4] == 0x72 &&
              rx[6] == 4 && rx[7] == 0,
              "Invalid MCU statistics response");

        uint32_t iterations = 0;
        for (unsigned int i = 0; i < 4; i++)
            iterations |= (uint32_t)rx[20 + i] << (8 * i);

        printf("MCU stress iterations: %u\n", iterations);
        printf("MCU nominal busy time: %.3f s\n",
               iterations * 250.0 / 1e6);
        check(iterations > 0, "MCU worker did not run");
        check(poll(&idle, 1, 20) == 0,
              "Unexpected RDY after LOAD query");
        puts("MCU CONCURRENT WORKER: PASS");
    }

    printf("Injected scheduling stalls: %u\n", stalls);
    printf("Corrupted frames rejected: %u\n", faults);
    puts("RDY HANDSHAKE: PASS");

    close(spi);
    close(req.fd);
    close(chip);
    return EXIT_SUCCESS;
}
