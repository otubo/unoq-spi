// SPDX-License-Identifier: GPL-2.0

#include <assert.h>
#include <stdio.h>
#include "../include/unoq_protocol.h"

int main(void)
{
    uint8_t frame[UNOQ_FRAME_SIZE];

    assert(unoq_crc16((const uint8_t *)"123456789", 9)
           == 0x29b1);

    puts("CRC16 known vector: PASS");

    unoq_frame(frame, UNOQ_PING, 42);
    unoq_seal(frame);

    assert(unoq_validate(frame) == UNOQ_OK);
    assert(unoq_get32(frame + 4) == 42);

    puts("Frame encoding and validation: PASS");

    for (unsigned int i = 0; i < 128; i++) {
        frame[i / 8] ^= 1U << (i % 8);

        assert(unoq_validate(frame) != UNOQ_OK);

        frame[i / 8] ^= 1U << (i % 8);
    }

    puts("Single-bit corruption detection: 128/128 PASS");
    puts("All protocol tests passed");

    return 0;
}
