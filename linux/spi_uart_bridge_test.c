#include "uart_transport.h"

int main(void)
{
    const unsigned int sizes[] = {
        1, 127, 128, 255, 256, 33, 200
    };

    uint8_t mode = SPI_MODE_0;
    uint8_t bits = 8;

    unsigned int total = 0;
    int result = 1;

    fd = open("/dev/spidev0.0", O_RDWR);

    if (fd < 0) {
        perror("open");
        return 1;
    }

    if (ioctl(fd, SPI_IOC_WR_MODE, &mode) < 0 ||
        ioctl(fd, SPI_IOC_WR_BITS_PER_WORD, &bits) < 0) {
        perror("SPI configuration");
        goto done;
    }

    for (unsigned int round = 0; round < 4; round++) {
        for (unsigned int j = 0;
             j < sizeof(sizes) / sizeof(sizes[0]); j++) {

            unsigned int len = sizes[j];
            uint8_t sent[CHUNK];
            uint8_t received[CHUNK * 2];
            uint8_t buf[CHUNK];

            for (unsigned int i = 0; i < len; i++)
                sent[i] = (uint8_t)((total + i) * 73 + 19);

            int n = exchange(sent, len, buf);

            if (n < 0)
                goto done;

            memcpy(received, buf, n);
            unsigned int count = n;

            for (int poll = 0;
                 count < len && poll < 50; poll++) {

                n = exchange(NULL, 0, buf);

                if (n < 0 || count + n > len)
                    goto done;

                memcpy(received + count, buf, n);
                count += n;
            }

            if (count != len ||
                memcmp(sent, received, len)) {
                fprintf(stderr,
                    "FAIL round=%u TX=%u RX=%u\n",
                    round + 1, len, count);
                goto done;
            }

            total += len;

            printf("Round %u: TX=%3u RX=%3u PASS\n",
                   round + 1, len, count);
        }
    }

    for (int i = 0; i < 5; i++) {
        uint8_t buf[CHUNK];
        if (exchange(NULL, 0, buf) != 0) {
            fprintf(stderr, "Unexpected residual data\n");
            goto done;
        }
    }

    printf("Verified bytes: %u\n", total);
    printf("SPI transactions: %u\n", transactions);
    printf("Pipeline/retry exchanges: %u\n", retries);
    puts("SPI UART BRIDGE: PASS");

    result = 0;

done:
    close(fd);
    return result;
}
