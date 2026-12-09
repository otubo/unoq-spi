#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/drivers/gpio.h>
// SPDX-License-Identifier: GPL-2.0

#include <Arduino.h>
#include <zephyr/device.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/drivers/crc.h>

#include "unoq_protocol_v2.h"

#define SPI_PEER DT_COMPAT_GET_ANY_STATUS_OKAY(zephyr_spi_slave)

static const struct device *const bus =
    DEVICE_DT_GET(DT_BUS(SPI_PEER));

static constexpr size_t N = UNOQ_V2_FRAME_SIZE;

alignas(16) static uint8_t tx[N];
alignas(16) static uint8_t rx[N];

static struct spi_config cfg = {};
static struct spi_buf tbuf = {tx, N};
static struct spi_buf rbuf = {rx, N};
static struct spi_buf_set tset = {&tbuf, 1};
static struct spi_buf_set rset = {&rbuf, 1};

static bool ready = false;

static const struct device *const crc_dev =
    DEVICE_DT_GET(DT_NODELABEL(crc));

static int validate_hw(const uint8_t *p)
{
    struct crc_ctx ctx = {};
    ctx.type = CRC32_IEEE;
    ctx.polynomial = CRC32_IEEE_POLY;
    ctx.seed = CRC32_IEEE_INIT_VAL;
    ctx.reversed = CRC_FLAG_REVERSE_INPUT |
                   CRC_FLAG_REVERSE_OUTPUT;
    int rc = crc_begin(crc_dev, &ctx);
    if (!rc)
        rc = crc_update(crc_dev, &ctx, p, UNOQ_V2_CRC_OFFSET);
    if (!rc)
        rc = crc_finish(crc_dev, &ctx);
    if (rc)
        return rc;
    return unoq_v2_validate_crc(p, N, ctx.result);
}

static void control_frame(uint8_t opcode)
{
    struct unoq_v2_meta m = {};

    m.channel = UNOQ_V2_CONTROL;
    m.opcode = opcode;

    unoq_v2_encode(
        static_cast<uint8_t *>(tbuf.buf),
        N, &m, nullptr, 0);
}

static const struct gpio_dt_spec rdy_gpio =
    GPIO_DT_SPEC_GET_BY_IDX(DT_PATH(zephyr_user), control_gpios, 0);
static bool rdy_active = false;

#ifdef UNOQ_RDY_MCU_STRESS
K_THREAD_STACK_DEFINE(stress_stack, 2048);
static struct k_thread stress_thread;
static atomic_t stress_active;
static atomic_t stress_iterations;

static void stress_worker(void *, void *, void *)
{
    while (true) {
        k_busy_wait(250);

        if (atomic_get(&stress_active))
            atomic_inc(&stress_iterations);

        k_sleep(K_MSEC(1));
    }
}
#endif



#include "uart_stream.h"

alignas(32) static uint8_t uart_cached_reply[N];
static uint32_t uart_last_seq;
static bool uart_have_reply;

static void uart_session_query(const uint8_t *frame, uint8_t *out)
{
    uint8_t payload[16] = {};
    uint32_t flags = 0;

    if (uart_have_reply)
        flags |= 1u << 0;

    if (atomic_get(&uart_busy))
        flags |= 1u << 1;

    if (atomic_get(&uart_head) != atomic_get(&uart_tail))
        flags |= 1u << 2;

    if (atomic_get(&uart_fault))
        flags |= 1u << 3;

    if (atomic_get(&uart_dropped))
        flags |= 1u << 4;

    memcpy(payload, frame + 20, 8);

    unoq_v2_put32(payload + 8,
        uart_have_reply ? uart_last_seq + 1u : 1u);

    unoq_v2_put32(payload + 12, flags);

    unoq_v2_meta meta = {};
    meta.channel = UNOQ_V2_CONTROL;
    meta.opcode = 0x79;

    unoq_v2_encode(out, N, &meta,
                   payload, sizeof(payload));
}

static void uart_request(const uint8_t *frame, uint8_t *out)
{
    uint32_t seq = unoq_v2_get32(frame + 8);

    if (uart_have_reply &&
        (seq == uart_last_seq || seq != uart_last_seq + 1u)) {
        memcpy(out, uart_cached_reply, N);
        return;
    }

    uint16_t len = unoq_v2_get16(frame + 6);

    int status = uart_stream_write(frame + 20, len);

    uint8_t payload[12 + UART_CHUNK] = {};

    unoq_v2_put32(payload, seq);
    unoq_v2_put32(payload + 4, (uint32_t)status);
    unoq_v2_put32(payload + 8, atomic_get(&uart_dropped));

    size_t received = uart_stream_read(
        payload + 12, UART_CHUNK);

    unoq_v2_meta meta = {};
    meta.channel = UNOQ_V2_CONTROL;
    meta.opcode = 0x77;

    unoq_v2_encode(
        uart_cached_reply, N, &meta,
        payload, 12 + received);

    uart_last_seq = seq;
    uart_have_reply = true;

    memcpy(out, uart_cached_reply, N);
}

void setup()
{
#ifdef UNOQ_RDY_MCU_STRESS
    k_thread_create(&stress_thread, stress_stack,
                    K_THREAD_STACK_SIZEOF(stress_stack),
                    stress_worker, nullptr, nullptr, nullptr,
                    K_PRIO_PREEMPT(0), 0, K_NO_WAIT);
#endif

    control_frame(0);

    cfg.frequency = 1000000;
    cfg.operation = SPI_WORD_SET(8) | SPI_OP_MODE_SLAVE;
    cfg.slave = 0;

    int rc = device_is_ready(bus) ? 0 : device_init(bus);

    ready = rc == 0 && device_is_ready(bus) && device_is_ready(crc_dev);
    if (ready)
        uart_stream_init();

}

void loop()
{
    if (!ready) {
        delay(1000);
        return;
    }

    while (true) {
        int rc = spi_transceive(
            bus, &cfg, &tset, &rset);

        if (rc != N) {
            control_frame(0xff);
            continue;
        }

        rc = validate_hw(
            static_cast<const uint8_t *>(rbuf.buf));

        if (rc != UNOQ_V2_OK) {
            control_frame(0xfe);
            continue;
        }

        // DMA completed and frame validated.
        // Reuse RX as TX without copying payload.
        void *tmp = tbuf.buf;
        const uint8_t *frame = (const uint8_t *)rbuf.buf;
        if (!rdy_active &&
            frame[3] == 0 &&
            frame[4] == 0x70 &&
            frame[6] == 4 &&
            frame[7] == 0 &&
            memcmp(frame + 20, "RDY1", 4) == 0) {
            if (gpio_pin_configure_dt(&rdy_gpio, GPIO_OUTPUT_INACTIVE) != 0) {
                control_frame(0xfd);
                return;
            }
            rdy_active = true;
#ifdef UNOQ_RDY_MCU_STRESS
            atomic_set(&stress_iterations, 0);
            atomic_set(&stress_active, 1);
#endif

        }
        if (rdy_active &&
            frame[3] == 0 &&
            frame[4] == 0x71 &&
            frame[6] == 4 &&
            frame[7] == 0 &&
            memcmp(frame + 20, "RDY0", 4) == 0) {
            if (gpio_pin_configure_dt(&rdy_gpio,
                                     GPIO_INPUT | GPIO_PULL_DOWN) != 0) {
                control_frame(0xfd);
                continue;
            }
            rdy_active = false;
#ifdef UNOQ_RDY_MCU_STRESS
            atomic_set(&stress_active, 0);
#endif

        }
#ifdef UNOQ_RDY_MCU_STRESS
        if (!rdy_active &&
            frame[3] == 0 &&
            frame[4] == 0x72 &&
            frame[6] == 4 &&
            frame[7] == 0 &&
            memcmp(frame + 20, "LOAD", 4) == 0) {
            uint32_t count = (uint32_t)atomic_get(&stress_iterations);
            uint8_t payload[4];
            for (unsigned int i = 0; i < 4; i++)
                payload[i] = (uint8_t)(count >> (8 * i));

            struct unoq_v2_meta m = {};
            m.channel = UNOQ_V2_CONTROL;
            m.opcode = 0x72;
            unoq_v2_encode(
                static_cast<uint8_t *>(tbuf.buf),
                N, &m, payload, sizeof(payload));
            continue;
        }
#endif
        if (frame[3] == UNOQ_V2_CONTROL &&
            frame[4] == 0x78 &&
            unoq_v2_get16(frame + 6) == 8) {
            uart_session_query(
                frame, static_cast<uint8_t *>(tbuf.buf));
            continue;
        }

        if (frame[3] == UNOQ_V2_CONTROL && frame[4] == 0x76) {
            uart_request(
                frame, static_cast<uint8_t *>(tbuf.buf));
            continue;
        }

        tbuf.buf = rbuf.buf;
        rbuf.buf = tmp;
    }
}
