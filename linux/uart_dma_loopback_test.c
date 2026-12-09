#include <stdint.h>
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/spi/spidev.h>
#include "../include/unoq_protocol_v2.h"

#define N UNOQ_V2_FRAME_SIZE

int main(void)
{
    uint8_t tx[N] = {0};
    uint8_t rx[N] = {0};
    uint8_t mode = SPI_MODE_0;
    uint8_t bits = 8;

    int fd = open("/dev/spidev0.0", O_RDWR);
    if (fd < 0) {
        perror("open");
        return 1;
    }

    if (ioctl(fd, SPI_IOC_WR_MODE, &mode) < 0 ||
        ioctl(fd, SPI_IOC_WR_BITS_PER_WORD, &bits) < 0) {
        perror("SPI configuration");
        close(fd);
        return 1;
    }

    struct spi_ioc_transfer tr = {
        .tx_buf = (uintptr_t)tx,
        .rx_buf = (uintptr_t)rx,
        .len = N,
        .speed_hz = 4000000,
        .bits_per_word = 8
    };

    int ret = ioctl(fd, SPI_IOC_MESSAGE(1), &tr);
    close(fd);

    if (ret != N) {
        fprintf(stderr, "SPI transfer failed: %d\n", ret);
        return 1;
    }

    ret = unoq_v2_validate(rx, N);
    if (ret || rx[3] != 0 || rx[4] != 0x75 ||
        unoq_v2_get16(rx + 6) != 16) {
        fprintf(stderr, "Invalid UART report: %d\n", ret);
        return 1;
    }

    int32_t status = (int32_t)unoq_v2_get32(rx + 20);
    uint32_t tx_count = unoq_v2_get32(rx + 24);
    uint32_t rx_count = unoq_v2_get32(rx + 28);
    uint32_t errors = unoq_v2_get32(rx + 32);

    printf("UART status: %d\n", status);
    printf("TX bytes: %u\n", tx_count);
    printf("RX bytes: %u\n", rx_count);
    printf("RX errors: %u\n", errors);

    if (status || tx_count != 128 ||
        rx_count != 128 || errors) {
        puts("UART DMA LOOPBACK: FAIL");
        return 1;
    }

    puts("UART DMA LOOPBACK: PASS");
    return 0;
}
