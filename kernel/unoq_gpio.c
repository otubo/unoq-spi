// SPDX-License-Identifier: GPL-2.0

#include <linux/module.h>
#include <linux/spi/spi.h>
#include <linux/gpio/driver.h>
#include <linux/mutex.h>
#include <linux/delay.h>
#include <linux/slab.h>
#include <linux/random.h>

#include "../include/unoq_protocol.h"

#define UNOQ_SPEED 4000000
static const u8 unoq_pins[] = {
    7, 2, 3, 6, 8, 9
};

struct unoq_gpio {
    struct spi_device *spi;
    struct gpio_chip chip;
    struct mutex lock;
    u32 sequence;
    u8 *tx;
    u8 *rx;
};

static const char *const unoq_names[] = {
    "D7", "D2", "D3", "D6", "D8", "D9",
};

static int unoq_transfer(struct unoq_gpio *ctx)
{
    struct spi_transfer tr = {
        .tx_buf = ctx->tx,
        .rx_buf = ctx->rx,
        .len = UNOQ_FRAME_SIZE,
        .speed_hz = UNOQ_SPEED,
        .bits_per_word = 8,
    };

    int ret;

    memset(ctx->rx, 0, UNOQ_FRAME_SIZE);

    ret = spi_sync_transfer(ctx->spi, &tr, 1);

    usleep_range(100, 200);

    return ret;
}

static int unoq_command(struct unoq_gpio *ctx,
                        u8 op, u8 pin, u8 arg, u8 value,
                        u8 *response)
{
    u32 seq;
    int ret;

    mutex_lock(&ctx->lock);

    seq = ++ctx->sequence;

    unoq_frame(ctx->tx, op, seq);

    ctx->tx[8] = pin;
    ctx->tx[9] = arg;
    ctx->tx[10] = value;

    unoq_seal(ctx->tx);

    ret = unoq_transfer(ctx);
    if (ret)
        goto out;

    unoq_frame(ctx->tx, UNOQ_NOP, ++ctx->sequence);
    unoq_seal(ctx->tx);

    ret = unoq_transfer(ctx);
    if (ret)
        goto out;

    if (unoq_validate(ctx->rx) != UNOQ_OK) {
        ret = -EBADMSG;
        goto out;
    }

    if (ctx->rx[3] != (op | UNOQ_RESPONSE) ||
        unoq_get32(ctx->rx + 4) != seq) {
        ret = -EPROTO;
        goto out;
    }

    switch (ctx->rx[8]) {
    case UNOQ_OK:
        ret = 0;
        break;
    case UNOQ_ERR_ARG:
        ret = -EINVAL;
        break;
    case UNOQ_ERR_STATE:
        ret = -EPERM;
        break;
    default:
        ret = -EIO;
        break;
    }

    if (!ret && response)
        memcpy(response, ctx->rx, UNOQ_FRAME_SIZE);

out:
    mutex_unlock(&ctx->lock);

    if (ret)
        dev_err_ratelimited(&ctx->spi->dev,
            "Command 0x%02x failed: %d\n", op, ret);

    return ret;
}

static int unoq_gpio_get(struct gpio_chip *gc,
                         unsigned int offset)
{
    struct unoq_gpio *ctx = gpiochip_get_data(gc);
    u8 rx[UNOQ_FRAME_SIZE];
    int ret;

    if (offset >= ARRAY_SIZE(unoq_pins))
        return -EINVAL;

    ret = unoq_command(ctx, UNOQ_GPIO_GET,
                       unoq_pins[offset], 0, 0, rx);

    return ret ? ret : !!rx[9];
}

static int unoq_gpio_set(struct gpio_chip *gc,
                         unsigned int offset, int value)
{
    struct unoq_gpio *ctx = gpiochip_get_data(gc);

    if (offset >= ARRAY_SIZE(unoq_pins))
        return -EINVAL;

    return unoq_command(ctx, UNOQ_GPIO_SET,
                        unoq_pins[offset], !!value, 0, NULL);
}

static int unoq_gpio_direction_input(struct gpio_chip *gc,
                                     unsigned int offset)
{
    struct unoq_gpio *ctx = gpiochip_get_data(gc);

    if (offset >= ARRAY_SIZE(unoq_pins))
        return -EINVAL;

    return unoq_command(ctx, UNOQ_GPIO_DIR,
                        unoq_pins[offset], 0, 0, NULL);
}

static int unoq_gpio_direction_output(struct gpio_chip *gc,
                                      unsigned int offset,
                                      int value)
{
    struct unoq_gpio *ctx = gpiochip_get_data(gc);

    if (offset >= ARRAY_SIZE(unoq_pins))
        return -EINVAL;

    return unoq_command(ctx, UNOQ_GPIO_DIR,
                        unoq_pins[offset], 1, !!value, NULL);
}

static int unoq_gpio_get_direction(struct gpio_chip *gc,
                                   unsigned int offset)
{
    struct unoq_gpio *ctx = gpiochip_get_data(gc);
    u8 rx[UNOQ_FRAME_SIZE];
    int ret;

    if (offset >= ARRAY_SIZE(unoq_pins))
        return -EINVAL;

    ret = unoq_command(ctx, UNOQ_GPIO_GET,
                       unoq_pins[offset], 0, 0, rx);

    return ret ? ret : !rx[10];
}

static int unoq_gpio_probe(struct spi_device *spi)
{
    struct device *dev = &spi->dev;
    struct unoq_gpio *ctx;
    u8 rx[UNOQ_FRAME_SIZE];
    int ret;

    ctx = devm_kzalloc(dev, sizeof(*ctx), GFP_KERNEL);
    if (!ctx)
        return -ENOMEM;

    ctx->tx = devm_kzalloc(dev, UNOQ_FRAME_SIZE, GFP_KERNEL);
    ctx->rx = devm_kzalloc(dev, UNOQ_FRAME_SIZE, GFP_KERNEL);

    if (!ctx->tx || !ctx->rx)
        return -ENOMEM;

    ctx->spi = spi;
    ctx->sequence = get_random_u32();

    mutex_init(&ctx->lock);

    spi->mode &= ~(SPI_CPOL | SPI_CPHA);
    spi->bits_per_word = 8;
    spi->max_speed_hz = UNOQ_SPEED;

    ret = spi_setup(spi);
    if (ret)
        return dev_err_probe(dev, ret, "SPI setup failed\n");

    ret = unoq_command(ctx, UNOQ_GET_CAPS, 0, 0, 0, rx);
    if (ret)
        return dev_err_probe(dev, ret, "MCU handshake failed\n");

    if ((unoq_get32(rx + 9) &
         (0x70000 | UNOQ_CAP_GPIO_MULTI)) !=
         (0x70000 | UNOQ_CAP_GPIO_MULTI))
        return -EOPNOTSUPP;

    ctx->chip.label = "unoq-stm32-gpio";
    ctx->chip.parent = dev;
    ctx->chip.owner = THIS_MODULE;
    ctx->chip.base = -1;
    ctx->chip.ngpio = ARRAY_SIZE(unoq_pins);
    ctx->chip.names = unoq_names;
    ctx->chip.can_sleep = true;

    ctx->chip.get = unoq_gpio_get;
    ctx->chip.set = unoq_gpio_set;
    ctx->chip.get_direction = unoq_gpio_get_direction;
    ctx->chip.direction_input = unoq_gpio_direction_input;
    ctx->chip.direction_output = unoq_gpio_direction_output;

    ret = devm_gpiochip_add_data(dev, &ctx->chip, ctx);

    if (ret)
        return dev_err_probe(dev, ret,
                             "GPIO chip registration failed\n");

    dev_info(dev, "Registered STM32 GPIO controller: 6 lines\n");

    return 0;
}

static const struct spi_device_id unoq_gpio_ids[] = {
    { "unoq-mcu", 0 },
    {}
};

static const struct of_device_id unoq_gpio_of_match[] = {
    { .compatible = "arduino,unoq-mcu" },
    {}
};

static struct spi_driver unoq_gpio_driver = {
    .driver = {
        .name = "unoq_gpio",
        .of_match_table = unoq_gpio_of_match,
    },
    .probe = unoq_gpio_probe,
    .id_table = unoq_gpio_ids,
};

module_spi_driver(unoq_gpio_driver);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Eduardo Otubo");
MODULE_DESCRIPTION("Arduino UNO Q native STM32 GPIO controller");
MODULE_VERSION("0.1.0");
