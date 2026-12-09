// SPDX-License-Identifier: GPL-2.0
#include <Arduino.h>
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/drivers/crc.h>
#include "unoq_protocol_v2.h"

#define SPI_PEER DT_COMPAT_GET_ANY_STATUS_OKAY(zephyr_spi_slave)

static const struct device *const bus =
    DEVICE_DT_GET(DT_BUS(SPI_PEER));
static const struct device *const crc_dev =
    DEVICE_DT_GET(DT_NODELABEL(crc));

static constexpr unsigned int ITER = 1000;
static constexpr size_t N = UNOQ_V2_FRAME_SIZE;
static constexpr size_t LEN = UNOQ_V2_CRC_OFFSET;

alignas(16) static uint8_t data[LEN];
alignas(16) static uint8_t tx[N];
alignas(16) static uint8_t rx[N];

static uint32_t ticks[3];
static uint32_t digest[3];
static int status;

typedef uint32_t (*crc_fn)(const uint8_t *, unsigned int);

static __attribute__((noinline)) uint32_t crc_bitwise(
    const uint8_t *p, unsigned int n)
{
    uint32_t crc = 0xffffffffU;
    while (n--) {
        crc ^= *p++;
        for (unsigned int i = 0; i < 8; i++)
            crc = (crc >> 1) ^
                ((crc & 1U) ? 0xedb88320U : 0U);
    }
    return crc ^ 0xffffffffU;
}

static __attribute__((noinline)) uint32_t crc_table(
    const uint8_t *p, unsigned int n)
{
    return unoq_v2_crc32(p, n);
}

static __attribute__((noinline)) uint32_t crc_hw(
    const uint8_t *p, unsigned int n)
{
    struct crc_ctx ctx = {};
    ctx.type = CRC32_IEEE;
    ctx.polynomial = CRC32_IEEE_POLY;
    ctx.seed = CRC32_IEEE_INIT_VAL;
    ctx.reversed = CRC_FLAG_REVERSE_INPUT |
                   CRC_FLAG_REVERSE_OUTPUT;

    int rc = crc_begin(crc_dev, &ctx);
    if (!rc)
        rc = crc_update(crc_dev, &ctx, p, n);
    if (!rc)
        rc = crc_finish(crc_dev, &ctx);
    if (rc) {
        status = rc;
        return 0;
    }
    return ctx.result;
}

static void benchmark(unsigned int index, crc_fn fn)
{
    uint32_t result = 0;
    uint32_t start = k_cycle_get_32();
    for (unsigned int i = 0; i < ITER; i++) {
        data[0] = (uint8_t)i;
        result += fn(data, LEN);
        if (status)
            break;
    }
    ticks[index] = k_cycle_get_32() - start;
    digest[index] = result;
}

static void run_tests()
{
    if (!device_is_ready(crc_dev)) {
        status = -100;
        return;
    }
    const uint8_t *vector =
        reinterpret_cast<const uint8_t *>("123456789");

    if (crc_bitwise(vector, 9) != 0xcbf43926U ||
        crc_table(vector, 9) != 0xcbf43926U ||
        crc_hw(vector, 9) != 0xcbf43926U) {
        if (!status)
            status = -101;
        return;
    }

    for (unsigned int i = 0; i < LEN; i++)
        data[i] = (uint8_t)(i * 37U + 11U);

    const unsigned int sizes[] = {1, 9, 64, 256, LEN};

    for (unsigned int n : sizes) {
        uint32_t expected = crc_bitwise(data, n);
        if (crc_table(data, n) != expected ||
            crc_hw(data, n) != expected) {
            if (!status)
                status = -102;
            return;
        }
    }

    benchmark(0, crc_bitwise);
    if (status)
        return;
    benchmark(1, crc_table);
    if (status)
        return;
    benchmark(2, crc_hw);
    if (status)
        return;

    if (digest[0] != digest[1] ||
        digest[1] != digest[2])
        status = -103;
}

static struct spi_config cfg = {};
static struct spi_buf tbuf = {tx, N};
static struct spi_buf rbuf = {rx, N};
static struct spi_buf_set tset = {&tbuf, 1};
static struct spi_buf_set rset = {&rbuf, 1};

static bool ready;

void setup()
{
    run_tests();

    uint8_t result[36] = {};
    unoq_v2_put32(result, (uint32_t)status);
    unoq_v2_put32(result + 4, ITER);
    unoq_v2_put32(result + 8,
        sys_clock_hw_cycles_per_sec());

    for (unsigned int i = 0; i < 3; i++) {
        unoq_v2_put32(result + 12 + i * 4, ticks[i]);
        unoq_v2_put32(result + 24 + i * 4, digest[i]);
    }

    struct unoq_v2_meta m = {};
    m.channel = UNOQ_V2_CONTROL;
    m.opcode = 0x20;

    unoq_v2_encode(tx, N, &m, result, sizeof(result));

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
    spi_transceive(bus, &cfg, &tset, &rset);
}
