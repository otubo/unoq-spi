#include <Arduino.h>
#include <zephyr/device.h>
#include <zephyr/drivers/spi.h>

#define SPI_PEER DT_COMPAT_GET_ANY_STATUS_OKAY(zephyr_spi_slave)

static const struct device *const bus =
    DEVICE_DT_GET(DT_BUS(SPI_PEER));

static constexpr size_t N = 256;

alignas(16) static uint8_t tx[N];
alignas(16) static uint8_t rx[N];

static struct spi_config cfg = {};
static struct spi_buf tbuf = {tx, N};
static struct spi_buf rbuf = {rx, N};
static struct spi_buf_set tset = {&tbuf, 1};
static struct spi_buf_set rset = {&rbuf, 1};

static bool ready = false;

void setup()
{
    memset(tx, 0xA5, N);

    cfg.frequency = 1000000;
    cfg.operation = SPI_WORD_SET(8) | SPI_OP_MODE_SLAVE;
    cfg.slave = 0;

    int rc = device_is_ready(bus) ? 0 : device_init(bus);

    ready = rc == 0 && device_is_ready(bus);
}

void loop()
{
    if (!ready) {
        delay(1000);
        return;
    }

    while (true) {
        int rc = spi_transceive(bus, &cfg, &tset, &rset);

        if (rc != N) {
            memset(tbuf.buf, 0, N);
            delay(5);
            continue;
        }

        // Swap DMA buffers after synchronous completion.
        void *tmp = tbuf.buf;
        tbuf.buf = rbuf.buf;
        rbuf.buf = tmp;
    }
}
