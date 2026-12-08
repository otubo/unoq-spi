// SPDX-License-Identifier: GPL-2.0

#ifndef UNOQ_PROTOCOL_V2_H
#define UNOQ_PROTOCOL_V2_H

#ifdef __KERNEL__
#include <linux/types.h>
#include <linux/string.h>
#else
#include <stdint.h>
#include <string.h>
#endif

#define UNOQ_V2_VERSION       2
#define UNOQ_V2_FRAME_SIZE    1536
#define UNOQ_V2_HEADER_SIZE   20
#define UNOQ_V2_CRC_OFFSET    1532
#define UNOQ_V2_MAX_PAYLOAD   1512

enum unoq_v2_channel {
    UNOQ_V2_CONTROL = 0,
    UNOQ_V2_GPIO    = 1,
    UNOQ_V2_NETWORK = 2,
};

enum unoq_v2_error {
    UNOQ_V2_OK          = 0,
    UNOQ_V2_ERR_SIZE    = -1,
    UNOQ_V2_ERR_MAGIC   = -2,
    UNOQ_V2_ERR_VERSION = -3,
    UNOQ_V2_ERR_CRC     = -4,
    UNOQ_V2_ERR_LENGTH  = -5,
    UNOQ_V2_ERR_CHANNEL = -6,
    UNOQ_V2_ERR_ARG     = -7,
    UNOQ_V2_ERR_RESERVED = -8,
};

struct unoq_v2_meta {
    uint8_t channel;
    uint8_t opcode;
    uint8_t flags;
    uint32_t seq;
    uint32_t ack;
    uint16_t credits;
};

static inline uint16_t unoq_v2_get16(const uint8_t *p)
{
    return (uint16_t)p[0] |
           ((uint16_t)p[1] << 8);
}

static inline uint32_t unoq_v2_get32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static inline void unoq_v2_put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static inline void unoq_v2_put32(uint8_t *p, uint32_t v)
{
    for (unsigned int i = 0; i < 4; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

/* CRC-32/ISO-HDLC, reflected polynomial. */
static inline uint32_t unoq_v2_crc32(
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

static inline void unoq_v2_seal(uint8_t *p)
{
    unoq_v2_put32(p + UNOQ_V2_CRC_OFFSET,
        unoq_v2_crc32(p, UNOQ_V2_CRC_OFFSET));
}

/* Source payload and destination frame must not overlap. */
static inline int unoq_v2_encode(
    uint8_t *p, unsigned int size,
    const struct unoq_v2_meta *m,
    const uint8_t *payload, unsigned int len)
{
    if (!p || !m || (len && !payload))
        return UNOQ_V2_ERR_ARG;

    if (size != UNOQ_V2_FRAME_SIZE)
        return UNOQ_V2_ERR_SIZE;

    if (len > UNOQ_V2_MAX_PAYLOAD)
        return UNOQ_V2_ERR_LENGTH;

    if (m->channel > UNOQ_V2_NETWORK)
        return UNOQ_V2_ERR_CHANNEL;

    memset(p, 0, UNOQ_V2_FRAME_SIZE);

    p[0] = 0x55;
    p[1] = 0x51;
    p[2] = UNOQ_V2_VERSION;
    p[3] = m->channel;
    p[4] = m->opcode;
    p[5] = m->flags;

    unoq_v2_put16(p + 6, (uint16_t)len);
    unoq_v2_put32(p + 8, m->seq);
    unoq_v2_put32(p + 12, m->ack);
    unoq_v2_put16(p + 16, m->credits);

    if (len)
        memcpy(p + UNOQ_V2_HEADER_SIZE, payload, len);

    unoq_v2_seal(p);

    return UNOQ_V2_OK;
}

static inline int unoq_v2_validate(
    const uint8_t *p, unsigned int size)
{
    if (!p)
        return UNOQ_V2_ERR_ARG;

    if (size != UNOQ_V2_FRAME_SIZE)
        return UNOQ_V2_ERR_SIZE;

    if (unoq_v2_get32(p + UNOQ_V2_CRC_OFFSET) !=
        unoq_v2_crc32(p, UNOQ_V2_CRC_OFFSET))
        return UNOQ_V2_ERR_CRC;

    if (p[0] != 0x55 || p[1] != 0x51)
        return UNOQ_V2_ERR_MAGIC;

    if (p[2] != UNOQ_V2_VERSION)
        return UNOQ_V2_ERR_VERSION;

    if (p[3] > UNOQ_V2_NETWORK)
        return UNOQ_V2_ERR_CHANNEL;

    if (unoq_v2_get16(p + 6) > UNOQ_V2_MAX_PAYLOAD)
        return UNOQ_V2_ERR_LENGTH;

    if (p[18] || p[19])
        return UNOQ_V2_ERR_RESERVED;

    return UNOQ_V2_OK;
}

static inline int unoq_v2_decode(
    const uint8_t *p, unsigned int size,
    struct unoq_v2_meta *m,
    const uint8_t **payload, uint16_t *len)
{
    int rc;

    if (!m || !payload || !len)
        return UNOQ_V2_ERR_ARG;

    rc = unoq_v2_validate(p, size);

    if (rc != UNOQ_V2_OK)
        return rc;

    m->channel = p[3];
    m->opcode  = p[4];
    m->flags   = p[5];
    m->seq     = unoq_v2_get32(p + 8);
    m->ack     = unoq_v2_get32(p + 12);
    m->credits = unoq_v2_get16(p + 16);

    *len = unoq_v2_get16(p + 6);
    *payload = p + UNOQ_V2_HEADER_SIZE;

    return UNOQ_V2_OK;
}

#endif
