#ifndef UNOQ_UART_LEGACY
#define UNOQ_UART_RDY
#endif

#include "uart_transport.h"

#include <pty.h>
#include <termios.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <errno.h>

#define DEVICE "/dev/unoq-modem"

static volatile sig_atomic_t running = 1;

static void stop_handler(int sig)
{
    (void)sig;
    running = 0;
}

static int deliver(int master, const uint8_t *buf, size_t len)
{
    while (len && running) {
        ssize_t n = write(master, buf, len);

        if (n > 0) {
            buf += n;
            len -= n;
            continue;
        }

        if (n < 0 && errno == EINTR)
            continue;

        if (n < 0 && errno == EAGAIN) {
            struct pollfd p = {
                .fd = master,
                .events = POLLOUT
            };

            if (poll(&p, 1, 1000) > 0)
                continue;
        }

        return -1;
    }

    return len ? -1 : 0;
}

int main(int argc, char **argv)
{
    int master = -1;
    int slave = -1;
    int linked = 0;
    int result = 1;

    uint64_t tx_bytes = 0;
    uint64_t rx_bytes = 0;

    uint8_t mode = SPI_MODE_0;
    uint8_t bits = 8;

    char name[128];
    struct termios tio;

    setvbuf(stdout, NULL, _IOLBF, 0);

    if (argc != 2) {
        fprintf(stderr, "Usage: %s initial-seq\n", argv[0]);
        return 1;
    }

    char *end;
    errno = 0;
    unsigned long initial = strtoul(argv[1], &end, 10);

    if (errno || end == argv[1] || *end ||
        initial > UINT32_MAX)
        return 1;

    seq = (uint32_t)initial;

    signal(SIGINT, stop_handler);
    signal(SIGTERM, stop_handler);

    fd = open("/dev/spidev0.0", O_RDWR);

    if (fd < 0) {
        perror("SPI open");
        return 1;
    }

    if (ioctl(fd, SPI_IOC_WR_MODE, &mode) < 0 ||
        ioctl(fd, SPI_IOC_WR_BITS_PER_WORD, &bits) < 0) {
        perror("SPI configuration");
        goto done;
    }

    if (openpty(&master, &slave, name, NULL, NULL)) {
        perror("openpty");
        goto done;
    }

    if (tcgetattr(slave, &tio))
        goto done;

    cfmakeraw(&tio);
    cfsetispeed(&tio, B115200);
    cfsetospeed(&tio, B115200);

    if (tcsetattr(slave, TCSANOW, &tio))
        goto done;

    if (fcntl(master, F_SETFL, O_NONBLOCK) < 0)
        goto done;

#ifdef UNOQ_UART_RDY
    if (rdy_start()) {
        fputs("RDY START: FAIL\n", stderr);
        goto done;
    }

    puts("RDY START: PASS");
#endif

    if (symlink(name, DEVICE)) {
        perror("symlink");
        goto done;
    }

    linked = 1;

    printf("Device: %s -> %s\n", DEVICE, name);
    printf("Initial sequence: %u\n", seq);
    puts("UNOQ MODEM DAEMON: READY");

    unsigned int idle_ms = 0;

    while (running) {
        if (idle_ms) {
            struct pollfd pfd = {
                .fd = master,
                .events = POLLIN,
            };

            int ready = poll(&pfd, 1, (int)idle_ms);

            if (ready < 0 && errno != EINTR) {
                perror("PTY poll");
                goto done;
            }

            if (!running)
                break;
        }

        uint8_t tx[CHUNK];
        uint8_t rx[CHUNK];

        ssize_t n = read(master, tx, sizeof(tx));

        if (n < 0) {
            if (errno == EAGAIN || errno == EINTR)
                n = 0;
            else {
                perror("PTY read");
                goto done;
            }
        }

        int count = exchange(tx, (size_t)n, rx);

        if (!running)
            break;

        if (count < 0) {
            fputs("Transport failure\n", stderr);
            goto done;
        }

        tx_bytes += n;

        if (count && deliver(master, rx, count)) {
            fputs("PTY delivery failure\n", stderr);
            goto done;
        }

        rx_bytes += count;

        if (n || count)
            idle_ms = 0;
        else if (idle_ms < 5)
            idle_ms++;
    }

    result = 0;

done:
#ifdef UNOQ_UART_RDY
    if (rdy_fd >= 0) {
        if (rdy_stop()) {
            puts("RDY STOP: FAIL - recovery required");
            result = 1;
        } else {
            puts("RDY STOP: PASS");
        }
    }

    printf("RDY events: %u\n", rdy_events);
#endif

    printf("UART TX bytes: %llu\n",
           (unsigned long long)tx_bytes);
    printf("UART RX bytes: %llu\n",
           (unsigned long long)rx_bytes);
    printf("SPI transactions: %u\n", transactions);
    printf("Pipeline/retries: %u\n", retries);
    printf("Next sequence: %u\n", seq);

    if (linked)
        unlink(DEVICE);

    if (master >= 0)
        close(master);

    if (slave >= 0)
        close(slave);

    close(fd);
    return result;
}
