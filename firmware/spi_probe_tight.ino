#include <Arduino.h>
#include <Arduino_RouterBridge.h>
#include <zephyr/device.h>
#include <zephyr/drivers/spi.h>

#define SPI_PEER DT_COMPAT_GET_ANY_STATUS_OKAY(zephyr_spi_slave)
static const struct device *const bus = DEVICE_DT_GET(DT_BUS(SPI_PEER));

static constexpr size_t N = 16;
static uint8_t tx[N] = {0x55, 0x4e, 0x4f, 0x51};
static uint8_t rx[N];
static struct spi_config cfg = {};
static struct spi_buf tbuf = {tx, N};
static struct spi_buf rbuf = {rx, N};
static struct spi_buf_set tset = {&tbuf, 1};
static struct spi_buf_set rset = {&rbuf, 1};
static bool ready = false;

void setup() {
    Serial.begin();
    cfg.frequency = 1000000;
    cfg.operation = SPI_WORD_SET(8) | SPI_OP_MODE_SLAVE;
    cfg.slave = 0;
    int rc = device_is_ready(bus) ? 0 : device_init(bus);
    ready = (rc == 0) && device_is_ready(bus);
}

void loop() {
    if (!ready) {
        delay(1000);
        return;
    }
    while (true) {
        memset(rx, 0, N);
        int rc = spi_transceive(bus, &cfg, &tset, &rset);
        if (rc < 0) {
            delay(5);
            continue;
        }
        // Return the previous transaction's data on the next transfer.
        tx[0] = 0xA1;
        tx[1] = rx[0];
        tx[2] = rx[1];
        tx[3] = rx[2];
        for (size_t i = 4; i < N; ++i) tx[i] = rx[i - 1];
    }
}
