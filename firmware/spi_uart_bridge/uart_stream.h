#ifndef UNOQ_UART_BAUD
#define UNOQ_UART_BAUD 921600U
#endif

#pragma once

#include <zephyr/drivers/uart.h>
#include <zephyr/sys/atomic.h>
#include <errno.h>

static const struct device *uart_dev =
    DEVICE_DT_GET(DT_NODELABEL(usart1));

static constexpr uint32_t UART_CHUNK = 256;
static constexpr uint32_t UART_RING_SIZE = 4096;

alignas(32) static uint8_t uart_dma_rx[2][UART_CHUNK];
alignas(32) static uint8_t uart_dma_tx[UART_CHUNK];

static uint8_t uart_ring[UART_RING_SIZE];

static atomic_t uart_head;
static atomic_t uart_tail;
static atomic_t uart_dropped;
static atomic_t uart_busy;
static atomic_t uart_fault;
static atomic_t uart_owned;

static void uart_stream_callback(
    const struct device *dev,
    struct uart_event *evt,
    void *user_data)
{
    switch (evt->type) {

    case UART_TX_DONE:
        atomic_set(&uart_busy, 0);
        break;

    case UART_TX_ABORTED:
        atomic_set(&uart_fault, -EIO);
        atomic_set(&uart_busy, 0);
        break;

    case UART_RX_RDY: {
        const uint8_t *src =
            evt->data.rx.buf + evt->data.rx.offset;

        uint32_t head = atomic_get(&uart_head);
        uint32_t tail = atomic_get(&uart_tail);

        for (size_t i = 0; i < evt->data.rx.len; i++) {
            if (head - tail >= UART_RING_SIZE) {
                atomic_inc(&uart_dropped);
                continue;
            }

            uart_ring[head & (UART_RING_SIZE - 1)] = src[i];
            head++;
        }

        atomic_set(&uart_head, head);
        break;
    }

    case UART_RX_BUF_REQUEST:
        for (int i = 0; i < 2; i++) {
            if (!atomic_test_and_set_bit(&uart_owned, i)) {
                int rc = uart_rx_buf_rsp(
                    dev, uart_dma_rx[i], UART_CHUNK);

                if (rc) {
                    atomic_clear_bit(&uart_owned, i);
                    atomic_set(&uart_fault, rc);
                }

                break;
            }
        }
        break;

    case UART_RX_BUF_RELEASED:
        for (int i = 0; i < 2; i++) {
            if (evt->data.rx_buf.buf == uart_dma_rx[i])
                atomic_clear_bit(&uart_owned, i);
        }
        break;

    case UART_RX_STOPPED:
        atomic_set(&uart_fault, -EIO);
        break;

    case UART_RX_DISABLED:
        atomic_set(&uart_fault, -EPIPE);
        break;

    default:
        break;
    }
}

static int uart_stream_init()
{
    if (!device_is_ready(uart_dev)) {
        atomic_set(&uart_fault, -ENODEV);
        return -ENODEV;
    }

    int rc = uart_callback_set(
        uart_dev, uart_stream_callback, nullptr);

    if (rc) {
        atomic_set(&uart_fault, rc);
        return rc;
    }

    atomic_set(&uart_owned, 1);

    struct uart_config stream_config = {};

    rc = uart_config_get(uart_dev, &stream_config);
    if (rc == 0) {
        stream_config.baudrate = UNOQ_UART_BAUD;
        rc = uart_configure(uart_dev, &stream_config);
    }

    if (rc == 0) {
        rc = uart_rx_enable(
            uart_dev, uart_dma_rx[0], UART_CHUNK, 2000);
    }

    if (rc)
        atomic_set(&uart_fault, rc);

    return rc;
}

static int uart_stream_write(
    const uint8_t *data, size_t len)
{
    if (atomic_get(&uart_fault))
        return atomic_get(&uart_fault);

    if (len > UART_CHUNK)
        return -EMSGSIZE;

    if (!len)
        return 0;

    if (!atomic_cas(&uart_busy, 0, 1))
        return -EAGAIN;

    memcpy(uart_dma_tx, data, len);

    int rc = uart_tx(
        uart_dev, uart_dma_tx, len, 100000);

    if (rc)
        atomic_set(&uart_busy, 0);

    return rc;
}

static size_t uart_stream_read(
    uint8_t *data, size_t capacity)
{
    uint32_t head = atomic_get(&uart_head);
    uint32_t tail = atomic_get(&uart_tail);

    size_t n = 0;

    while (tail != head && n < capacity) {
        data[n++] = uart_ring[tail & (UART_RING_SIZE - 1)];
        tail++;
    }

    atomic_set(&uart_tail, tail);
    return n;
}
