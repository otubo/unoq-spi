#include <Arduino.h>
#include <zephyr/device.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <errno.h>
#include <string.h>
#include "unoq_protocol_v2.h"

#define SPI_PEER DT_COMPAT_GET_ANY_STATUS_OKAY(zephyr_spi_slave)

static const struct device *uart_dev =
    DEVICE_DT_GET(DT_NODELABEL(usart1));

static const struct device *spi_dev =
    DEVICE_DT_GET(DT_BUS(SPI_PEER));

static constexpr size_t N = UNOQ_V2_FRAME_SIZE;
static constexpr size_t LEN = 128;

alignas(32) static uint8_t uart_out[LEN];
alignas(32) static uint8_t uart_in[256];
alignas(32) static uint8_t reply[N];
alignas(32) static uint8_t request[N];

static struct k_sem tx_done;
static struct k_sem rx_done;
static struct k_sem rx_disabled;

static atomic_t rx_count;
static atomic_t tx_count;
static atomic_t rx_error;

static void uart_event_cb(const struct device *dev,
                          struct uart_event *evt,
                          void *user_data)
{
    switch (evt->type) {
    case UART_TX_DONE:
        atomic_set(&tx_count, evt->data.tx.len);
        k_sem_give(&tx_done);
        break;

    case UART_TX_ABORTED:
        atomic_set(&tx_count, -EIO);
        k_sem_give(&tx_done);
        break;

    case UART_RX_RDY:
        atomic_add(&rx_count, evt->data.rx.len);

        if (atomic_get(&rx_count) >= LEN)
            k_sem_give(&rx_done);
        break;

    case UART_RX_STOPPED:
        atomic_set(&rx_error, evt->data.rx_stop.reason);
        k_sem_give(&rx_done);
        break;

    case UART_RX_DISABLED:
        k_sem_give(&rx_disabled);
        break;

    default:
        break;
    }
}

static int loopback_test()
{
    if (!device_is_ready(uart_dev))
        return -ENODEV;

    k_sem_init(&tx_done, 0, 1);
    k_sem_init(&rx_done, 0, 1);
    k_sem_init(&rx_disabled, 0, 1);

    for (size_t i = 0; i < LEN; i++)
        uart_out[i] = (uint8_t)(i * 73 + 19);

    memset(uart_in, 0, sizeof(uart_in));

    int ret = uart_callback_set(
        uart_dev, uart_event_cb, nullptr);

    if (ret)
        return ret;

    ret = uart_rx_enable(
        uart_dev, uart_in, sizeof(uart_in), 2000);

    if (ret)
        return ret;

    ret = uart_tx(
        uart_dev, uart_out, LEN, 100000);

    if (!ret) {
        if (k_sem_take(&tx_done, K_MSEC(250))) {
            uart_tx_abort(uart_dev);
            ret = -ETIMEDOUT;
        } else if (atomic_get(&tx_count) != LEN) {
            ret = -EIO;
        } else if (k_sem_take(&rx_done, K_MSEC(250))) {
            ret = -ETIMEDOUT;
        }
    }

    uart_rx_disable(uart_dev);

    if (k_sem_take(&rx_disabled, K_MSEC(250)))
        return -ETIMEDOUT;

    if (ret)
        return ret;

    if (atomic_get(&rx_error))
        return -EIO;

    if (atomic_get(&rx_count) != LEN)
        return -EMSGSIZE;

    return memcmp(uart_in, uart_out, LEN) ? -EBADMSG : 0;
}

void setup()
{
    int rc = device_is_ready(spi_dev) ? 0 : device_init(spi_dev);

    if (rc != 0 || !device_is_ready(spi_dev))
        return;

    int result = loopback_test();

    uint8_t payload[16] = {};

    unoq_v2_put32(payload, (uint32_t)result);
    unoq_v2_put32(payload + 4, atomic_get(&tx_count));
    unoq_v2_put32(payload + 8, atomic_get(&rx_count));
    unoq_v2_put32(payload + 12, atomic_get(&rx_error));

    unoq_v2_meta meta = {};
    meta.channel = 0;
    meta.opcode = 0x75;

    unoq_v2_encode(reply, N, &meta, payload, sizeof(payload));
}

void loop()
{
    static struct spi_config cfg = {};
    cfg.frequency = 1000000;
    cfg.operation = SPI_WORD_SET(8) | SPI_OP_MODE_SLAVE;
    cfg.slave = 0;

    struct spi_buf tx = {reply, N};
    struct spi_buf rx = {request, N};
    struct spi_buf_set ts = {&tx, 1};
    struct spi_buf_set rs = {&rx, 1};

    if (device_is_ready(spi_dev))
        spi_transceive(spi_dev, &cfg, &ts, &rs);
}
