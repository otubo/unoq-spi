// SPDX-License-Identifier: GPL-2.0

#include <assert.h>
#include <stdio.h>
#include "../include/unoq_protocol_v2.h"

int main(void)
{
    uint8_t frame[UNOQ_V2_FRAME_SIZE];
    uint8_t data[UNOQ_V2_MAX_PAYLOAD];

    struct unoq_v2_meta in = {
        UNOQ_V2_NETWORK,
        1,
        0,
        0x12345678U,
        0xabcdef01U,
        32
    };

    struct unoq_v2_meta out;

    const uint8_t *payload;
    uint16_t len;

    assert(unoq_v2_crc32(
        (const uint8_t *)"123456789", 9)
        == 0xcbf43926U);

    puts("CRC32 known vector: PASS");

    for (unsigned int i = 0; i < sizeof(data); i++)
        data[i] = (uint8_t)(i * 37U + 11U);

    const unsigned int sizes[] = {
        0, 1, 16, 64, 256, 512,
        1000, 1280, 1500, 1512
    };

    for (unsigned int i = 0;
         i < sizeof(sizes) / sizeof(sizes[0]); i++) {

        unsigned int n = sizes[i];

        assert(unoq_v2_encode(
            frame, sizeof(frame), &in,
            n ? data : NULL, n) == UNOQ_V2_OK);

        assert(unoq_v2_decode(
            frame, sizeof(frame), &out,
            &payload, &len) == UNOQ_V2_OK);

        assert(len == n);
        assert(out.channel == in.channel);
        assert(out.opcode == in.opcode);
        assert(out.flags == in.flags);
        assert(out.seq == in.seq);
        assert(out.ack == in.ack);
        assert(out.credits == in.credits);
        assert(memcmp(payload, data, n) == 0);

        for (unsigned int j = UNOQ_V2_HEADER_SIZE + n;
             j < UNOQ_V2_CRC_OFFSET; j++)
            assert(frame[j] == 0);

        printf("Payload %u bytes: PASS\n", n);
    }

    assert(frame[8]  == 0x78);
    assert(frame[9]  == 0x56);
    assert(frame[10] == 0x34);
    assert(frame[11] == 0x12);

    puts("Wire endianness: PASS");

    assert(unoq_v2_encode(
        frame, sizeof(frame), &in, data,
        UNOQ_V2_MAX_PAYLOAD + 1)
        == UNOQ_V2_ERR_LENGTH);

    assert(unoq_v2_encode(
        frame, sizeof(frame), &in, NULL, 1)
        == UNOQ_V2_ERR_ARG);

    assert(unoq_v2_validate(
        frame, sizeof(frame) - 1)
        == UNOQ_V2_ERR_SIZE);

    puts("Buffer boundary validation: PASS");

    frame[0] = 0;
    unoq_v2_seal(frame);

    assert(unoq_v2_validate(frame, sizeof(frame))
        == UNOQ_V2_ERR_MAGIC);

    frame[0] = 0x55;
    frame[2] = 3;
    unoq_v2_seal(frame);

    assert(unoq_v2_validate(frame, sizeof(frame))
        == UNOQ_V2_ERR_VERSION);

    frame[2] = UNOQ_V2_VERSION;
    frame[3] = 0xff;
    unoq_v2_seal(frame);

    assert(unoq_v2_validate(frame, sizeof(frame))
        == UNOQ_V2_ERR_CHANNEL);

    frame[3] = UNOQ_V2_NETWORK;
    unoq_v2_put16(frame + 6, 1513);
    unoq_v2_seal(frame);

    assert(unoq_v2_validate(frame, sizeof(frame))
        == UNOQ_V2_ERR_LENGTH);

    unoq_v2_put16(frame + 6, 1512);
    frame[18] = 1;
    unoq_v2_seal(frame);

    assert(unoq_v2_validate(frame, sizeof(frame))
        == UNOQ_V2_ERR_RESERVED);

    puts("Malformed frame rejection: PASS");

    assert(unoq_v2_encode(
        frame, sizeof(frame), &in,
        data, sizeof(data)) == UNOQ_V2_OK);

    for (unsigned int i = 0;
         i < sizeof(frame) * 8; i++) {

        frame[i / 8] ^= 1U << (i % 8);

        assert(unoq_v2_validate(frame, sizeof(frame))
            == UNOQ_V2_ERR_CRC);

        frame[i / 8] ^= 1U << (i % 8);
    }

    assert(unoq_v2_validate(frame, sizeof(frame))
        == UNOQ_V2_OK);

    printf("Single-bit corruption detection: "
           "%u/%u PASS\n",
           UNOQ_V2_FRAME_SIZE * 8U,
           UNOQ_V2_FRAME_SIZE * 8U);

    puts("All protocol v2 tests passed");

    return 0;
}
