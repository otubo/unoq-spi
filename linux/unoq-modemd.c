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
#include <sys/file.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <stddef.h>
#include <sys/stat.h>
#include <time.h>

#define DEVICE "/dev/unoq-modem"

static volatile sig_atomic_t running = 1;

static void stop_handler(int sig)
{
    (void)sig;
    running = 0;
}

static uint64_t now_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);

    return (uint64_t)ts.tv_sec * 1000u +
           (uint64_t)ts.tv_nsec / 1000000u;
}

static int deliver(int master, const uint8_t *buf,
                   size_t len, uint64_t *delivered)
{
    uint64_t deadline = now_ms() + 3000;

    while (len) {
        if (now_ms() >= deadline)
            return -1;

        ssize_t n = write(master, buf, len);

        if (n > 0) {
            buf += n;
            len -= n;
            *delivered += (uint64_t)n;
            continue;
        }

        if (n < 0 && errno == EINTR)
            continue;

        if (n < 0 && errno == EAGAIN) {
            struct pollfd p = {
                .fd = master,
                .events = POLLOUT
            };

            poll(&p, 1, 100);
            continue;
        }

        return -1;
    }

    return 0;
}

static int notify_systemd(const char *message)
{
    const char *path = getenv("NOTIFY_SOCKET");

    if (!path)
        return 0;

    struct sockaddr_un address = { .sun_family = AF_UNIX };
    size_t length = strlen(path);

    if (length < 2 || length >= sizeof(address.sun_path) ||
        (path[0] != '/' && path[0] != '@')) {
        errno = EINVAL;
        return -1;
    }

    memcpy(address.sun_path, path, length);
    if (path[0] == '@')
        address.sun_path[0] = 0;
    else
        length++;

    int socket_fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (socket_fd < 0)
        return -1;

    ssize_t sent;
    do {
        sent = sendto(socket_fd, message, strlen(message), MSG_NOSIGNAL,
                      (struct sockaddr *)&address,
                      offsetof(struct sockaddr_un, sun_path) + length);
    } while (sent < 0 && errno == EINTR);

    int saved_errno = errno;
    close(socket_fd);
    errno = saved_errno;
    return sent < 0 ? -1 : 0;
}

static int recover_device_link(void)
{
    struct stat st;

    if (lstat(DEVICE, &st) < 0)
        return errno == ENOENT ? 0 : -1;

    if (!S_ISLNK(st.st_mode) || st.st_uid != 0) {
        fputs("Unexpected modem device entry\n", stderr);
        return -1;
    }

    char target[128];

    ssize_t n = readlink(DEVICE, target, sizeof(target) - 1);

    if (n <= 0 || n >= (ssize_t)sizeof(target) - 1)
        return -1;

    target[n] = 0;

    if (strncmp(target, "/dev/pts/", 9) ||
        !target[9] ||
        strspn(target + 9, "0123456789") != strlen(target + 9)) {
        fputs("Unexpected modem symlink target\n", stderr);
        return -1;
    }

    if (unlink(DEVICE))
        return -1;

    puts("STALE DEVICE LINK: REMOVED");
    return 0;
}

static int session_query(int verify)
{
    uint8_t tx[N] = {0};
    uint8_t rx[N] = {0};
    uint8_t nonce[8];

    if (getrandom(nonce, sizeof(nonce), 0) != sizeof(nonce)) {
        perror("Session nonce");
        return -1;
    }

    tx[0] = 0x55;
    tx[1] = 0x51;
    tx[2] = 2;
    tx[3] = 0;
    tx[4] = 0x78;

    unoq_v2_put16(tx + 6, sizeof(nonce));
    memcpy(tx + 20, nonce, sizeof(nonce));
    unoq_v2_put32(tx + N - 4, crc32(tx, N - 4));

    struct spi_ioc_transfer tr = {
        .tx_buf = (uintptr_t)tx,
        .rx_buf = (uintptr_t)rx,
        .len = N,
        .speed_hz = 4000000,
        .bits_per_word = 8
    };

    for (int attempt = 0; attempt < 10 && (running || verify); attempt++) {
#ifdef UNOQ_UART_RDY
        tr.speed_hz = 24000000;

        if (rdy_wait())
            return -1;
#else
        usleep(10000);
#endif

        if (ioctl(fd, SPI_IOC_MESSAGE(1), &tr) != N) {
            perror("Session SPI transfer");
            return -1;
        }

        if (unoq_v2_validate(rx, N) ||
            rx[3] != 0 || rx[4] != 0x79 ||
            unoq_v2_get16(rx + 6) != 16 ||
            memcmp(rx + 20, nonce, sizeof(nonce)))
            continue;

        uint32_t next = unoq_v2_get32(rx + 28);
        uint32_t flags = unoq_v2_get32(rx + 32);

        printf("Session flags: 0x%08x\n", flags);

        if (flags & ~1u) {
            fputs("UART session is not clean\n", stderr);
            return -1;
        }

        if (verify) {
            if (next != seq) {
                fputs("Shutdown sequence mismatch\n", stderr);
                return -1;
            }

            puts("SESSION DRAIN: PASS");
            return 0;
        }

        seq = next;

        printf("SESSION SYNC: PASS next=%u\n", seq);
        return 0;
    }

    fputs("SESSION SYNC: FAIL\n", stderr);
    return -1;
}

int main(int argc, char **argv)
{
    int master = -1;
    int slave = -1;
    int linked = 0;
    int result = 1;

    uint64_t tx_bytes = 0;
    uint64_t rx_bytes = 0;
    uint64_t delivered_bytes = 0;

    uint8_t mode = SPI_MODE_0;
    uint8_t bits = 8;

    char name[128];
    struct termios tio;

    setvbuf(stdout, NULL, _IOLBF, 0);

    if (argc > 2) {
        fprintf(stderr, "Usage: %s [initial-seq]\n", argv[0]);
        return 1;
    }

    if (argc == 2) {
        char *end;
        errno = 0;
        unsigned long initial = strtoul(argv[1], &end, 10);

        if (errno || end == argv[1] || *end ||
            initial > UINT32_MAX)
            return 1;

        seq = (uint32_t)initial;
    }

    signal(SIGINT, stop_handler);
    signal(SIGTERM, stop_handler);

    fd = open("/dev/spidev0.0", O_RDWR);

    if (fd < 0) {
        perror("SPI open");
        return 1;
    }

    if (flock(fd, LOCK_EX | LOCK_NB) < 0) {
        perror("SPI exclusive ownership");
        close(fd);
        return 1;
    }

    puts("SPI OWNERSHIP: ACQUIRED");

    if (recover_device_link()) {
        fputs("Device link recovery failed\n", stderr);
        goto done;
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

    if (argc == 1 && session_query(0))
        goto done;

    if (symlink(name, DEVICE)) {
        perror("symlink");
        goto done;
    }

    linked = 1;

    printf("Device: %s -> %s\n", DEVICE, name);
    printf("Initial sequence: %u\n", seq);
    if (running && notify_systemd("READY=1") < 0) {
        perror("systemd readiness notification");
        goto done;
    }

    if (running)
        puts("UNOQ MODEM DAEMON: READY");

    unsigned int idle_ms = 0;
    unsigned int quiet = 0;
    uint64_t drain_deadline = 0;

    while (1) {
        if (!running) {
            if (!drain_deadline) {
                if (notify_systemd("STOPPING=1") < 0)
                    perror("systemd shutdown notification");

                puts("UART DRAIN: START");
                drain_deadline = now_ms() + 3000;
            }

            if (now_ms() >= drain_deadline) {
                fputs("UART drain timeout\n", stderr);
                goto done;
            }
        }

        if (idle_ms && running) {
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
                continue;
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

        if (count < 0) {
            fputs("Transport failure\n", stderr);
            goto done;
        }

        tx_bytes += n;

        rx_bytes += count;

        if (count && deliver(master, rx, count,
                             &delivered_bytes)) {
            fputs("PTY delivery failure\n", stderr);
            goto done;
        }

        if (!running) {
            quiet = (n || count) ? 0 : quiet + 1;

            if (quiet >= 5)
                break;

            usleep(5000);
        }

        if (n || count)
            idle_ms = 0;
        else if (idle_ms < 5)
            idle_ms++;
    }

    if (argc == 1 && session_query(1))
        goto done;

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
    printf("PTY delivered bytes: %llu\n",
           (unsigned long long)delivered_bytes);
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
