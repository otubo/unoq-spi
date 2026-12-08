#define UNOQ_UART_RDY
#include "uart_transport.h"

#include <time.h>

int main(void)
{
    uint8_t mode = SPI_MODE_0;
    uint8_t bits = 8;
    uint8_t tx[CHUNK], rx[CHUNK];
    unsigned int total = 0;
    int result = 1;
    struct timespec start, end;

    seq = 62;

    fd = open("/dev/spidev0.0", O_RDWR);
    if (fd < 0)
        return 1;

    if (ioctl(fd, SPI_IOC_WR_MODE, &mode) < 0 ||
        ioctl(fd, SPI_IOC_WR_BITS_PER_WORD, &bits) < 0)
        goto done;

    if (rdy_start()) {
        puts("RDY START: FAIL");
        goto done;
    }

    puts("RDY START: PASS");
    clock_gettime(CLOCK_MONOTONIC, &start);

    for (unsigned int round = 0; round < 64; round++) {
        for (unsigned int i = 0; i < CHUNK; i++)
            tx[i] = (uint8_t)(round * 37 + i * 19);

        unsigned int offset = 0;
        int n = exchange(tx, CHUNK, rx);

        for (int attempt = 0; attempt < 30; attempt++) {
            if (n < 0 || offset + n > CHUNK)
                goto done;

            if (memcmp(tx + offset, rx, n))
                goto done;

            offset += n;

            if (offset == CHUNK)
                break;

            n = exchange(NULL, 0, rx);
        }

        if (offset != CHUNK)
            goto done;

        total += CHUNK;

        if ((round + 1) % 16 == 0)
            printf("Verified: %u bytes\n", total);
    }

    if (exchange(NULL, 0, rx) != 0)
        goto done;

    clock_gettime(CLOCK_MONOTONIC, &end);

    double elapsed = end.tv_sec - start.tv_sec +
        (end.tv_nsec - start.tv_nsec) / 1e9;

    printf("Elapsed: %.6f seconds\n", elapsed);
    printf("Throughput: %.0f bit/s\n", total * 8.0 / elapsed);
    result = 0;

done:
    if (rdy_fd >= 0) {
        if (rdy_stop()) {
            puts("RDY STOP: FAIL - recovery required");
            result = 1;
        } else {
            puts("RDY STOP: PASS");
        }
    }

    printf("Verified bytes: %u\n", total);
    printf("SPI transactions: %u\n", transactions);
    printf("RDY events: %u\n", rdy_events);
    printf("Next sequence: %u\n", seq);

    puts(result ? "UART RDY: FAIL" : "UART RDY: PASS");

    close(fd);
    return result;
}
