// SPDX-License-Identifier: GPL-2.0

#include <linux/module.h>
#include <linux/spi/spi.h>
#include <linux/delay.h>
#include <linux/slab.h>
#include <linux/ktime.h>

#define FRAME_SIZE 16
#define SPI_SPEED 4000000
#define ITERATIONS 1000

static int unoq_spi_probe(struct spi_device *spi)
{
    struct device *dev = &spi->dev;
    u8 *tx, *rx;
    u8 previous[FRAME_SIZE] = {};
    unsigned int passed = 0;
    unsigned int failed = 0;
    u64 total_ns = 0;
    int ret, i, j;

    tx = devm_kzalloc(dev, FRAME_SIZE, GFP_KERNEL);
    rx = devm_kzalloc(dev, FRAME_SIZE, GFP_KERNEL);

    if (!tx || !rx)
        return -ENOMEM;

    spi->mode &= ~(SPI_CPOL | SPI_CPHA);
    spi->bits_per_word = 8;
    spi->max_speed_hz = SPI_SPEED;

    ret = spi_setup(spi);
    if (ret)
        return dev_err_probe(dev, ret, "SPI setup failed\n");

    dev_info(dev, "UNO Q SPI transport initialized\n");
    dev_info(dev, "Testing at %u Hz\n", SPI_SPEED);

    for (i = 0; i <= ITERATIONS; i++) {
        struct spi_transfer transfer = {
            .tx_buf = tx,
            .rx_buf = rx,
            .len = FRAME_SIZE,
            .speed_hz = SPI_SPEED,
            .bits_per_word = 8,
        };

        u64 start, elapsed;

        memset(rx, 0, FRAME_SIZE);

        for (j = 0; j < FRAME_SIZE; j++)
            tx[j] = (u8)(i * 17 + j);

        tx[0] = i & 0xff;
        tx[1] = (i >> 8) & 0xff;

        start = ktime_get_ns();

        ret = spi_sync_transfer(spi, &transfer, 1);

        elapsed = ktime_get_ns() - start;

        if (ret)
            return dev_err_probe(dev, ret,
                                 "SPI transfer failed\n");

        if (i > 0) {
            total_ns += elapsed;

            if (rx[0] == 0xA1 &&
                !memcmp(rx + 1, previous, 15)) {
                passed++;
            } else {
                failed++;

                if (failed <= 5)
                    dev_warn(dev,
                             "Frame %d mismatch: %*ph\n",
                             i, FRAME_SIZE, rx);
            }
        }

        memcpy(previous, tx, FRAME_SIZE);

        usleep_range(100, 200);
    }

    dev_info(dev, "Results: %u passed, %u failed\n",
             passed, failed);

    dev_info(dev, "Average transfer latency: %llu ns\n",
             total_ns / ITERATIONS);

    return failed ? -EIO : 0;
}

static void unoq_spi_remove(struct spi_device *spi)
{
    dev_info(&spi->dev, "UNO Q SPI transport removed\n");
}

static const struct of_device_id unoq_spi_of_match[] = {
    { .compatible = "arduino,unoq-mcu" },
    {}
};

static const struct spi_device_id unoq_spi_ids[] = {
    { "unoq-mcu", 0 },
    {}
};

static struct spi_driver unoq_spi_driver = {
    .driver = {
        .name = "unoq_spi",
        .of_match_table = unoq_spi_of_match,
    },
    .probe = unoq_spi_probe,
    .remove = unoq_spi_remove,
    .id_table = unoq_spi_ids,
};

module_spi_driver(unoq_spi_driver);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Eduardo Otubo");
MODULE_DESCRIPTION("Arduino UNO Q STM32 SPI transport");
MODULE_VERSION("0.1.0");
