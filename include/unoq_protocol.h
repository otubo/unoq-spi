// SPDX-License-Identifier: GPL-2.0

#ifndef UNOQ_PROTOCOL_H
#define UNOQ_PROTOCOL_H

#ifdef __KERNEL__
#include <linux/types.h>
#include <linux/string.h>
#else
#include <stdint.h>
#include <string.h>
#endif

#define UNOQ_FRAME_SIZE 16
#define UNOQ_VERSION    1
#define UNOQ_RESPONSE   0x80
#define UNOQ_CAP_GPIO_MULTI (1U << 19)

enum unoq_opcode {
    UNOQ_NOP          = 0x00,
    UNOQ_PING         = 0x01,
    UNOQ_GET_VERSION  = 0x02,
    UNOQ_GET_CAPS     = 0x03,
    UNOQ_GET_STATS    = 0x04,
    UNOQ_GPIO_GET     = 0x10,
    UNOQ_GPIO_SET     = 0x11,
    UNOQ_GPIO_DIR     = 0x12,
};

enum unoq_status {
    UNOQ_OK          = 0,
    UNOQ_ERR_CRC     = 1,
    UNOQ_ERR_VERSION = 2,
    UNOQ_ERR_OPCODE  = 3,
    UNOQ_ERR_ARG     = 4,
    UNOQ_ERR_SPI     = 5,
    UNOQ_ERR_MAGIC   = 6,
    UNOQ_ERR_GPIO    = 7,
    UNOQ_ERR_STATE   = 8,
};

static inline uint16_t unoq_crc16(const uint8_t *p, unsigned int n)
{
    uint16_t crc = 0xffff;

    while (n--) {
        crc ^= (uint16_t)*p++ << 8;

        for (int i = 0; i < 8; i++)
            crc = (crc & 0x8000)
                ? (crc << 1) ^ 0x1021
                : crc << 1;
    }

    return crc;
}

static inline uint32_t unoq_get32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static inline void unoq_put32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

static inline void unoq_seal(uint8_t *p)
{
    uint16_t crc = unoq_crc16(p, 14);

    p[14] = (uint8_t)crc;
    p[15] = (uint8_t)(crc >> 8);
}

static inline int unoq_validate(const uint8_t *p)
{
    uint16_t crc = p[14] | ((uint16_t)p[15] << 8);

    if (crc != unoq_crc16(p, 14))
        return UNOQ_ERR_CRC;

    if (p[0] != 0x55 || p[1] != 0x51)
        return UNOQ_ERR_MAGIC;

    if (p[2] != UNOQ_VERSION)
        return UNOQ_ERR_VERSION;

    return UNOQ_OK;
}

static inline void unoq_frame(uint8_t *p, uint8_t op,
                              uint32_t seq)
{
    memset(p, 0, UNOQ_FRAME_SIZE);

    p[0] = 0x55;
    p[1] = 0x51;
    p[2] = UNOQ_VERSION;
    p[3] = op;

    unoq_put32(p + 4, seq);
}

#endif
