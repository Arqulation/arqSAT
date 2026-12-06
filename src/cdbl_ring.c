/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Disc authentication's ring for the low-level CD block: the sectors past the lead-out whose
 * re-scrambled stream the firmware compares with a row of the logo in its own ROM. A disc image
 * holds none, so they are built from the dump's tables at every position a check can read. A C
 * port of LysergicWarp's CD block emulator
 * (https://github.com/LysergicWarp/Sega-Saturn-CDB-Emulator, commit 303de90), scripts/ring/ring.py,
 * scripts/ring/make.py and cdblock/disc.py:
 *
 *   Copyright (c) 2026, LysergicWarp. BSD 3-Clause License; see cdbl_sh1.c for its terms. */
#include <string.h>

#include "cdbl_disc.h"

enum {
    SECTOR = 2352,
    SMALL_FRAME = 24,
    SECTOR_SMALL_FRAMES = 98,
    COMPARE_START = 196 * SMALL_FRAME,
    COMPARE_BYTES = 884,
    LOGO_COLUMNS = 106,
    SET = 0xa8,
    CLEAR = 0x59,
    /* CDB105 table addresses; CDB106 and YGR022 hold them 0x10 later. */
    LOGO_BITMAP = 0x8fb4,
    SMALL_FRAME_SPREAD = 0x90d4,
    COLUMN_BYTES = 0x9104,
    /* A check reads logo row zone + pass at 66:30:50 + 1470 frames a row + 21 a column. */
    FIRST_POSITION = 0x49124,
    ZONE_FRAMES = 1470,
    COLUMN_FRAMES = 21,
    RING_ROWS = 15,
    RING_COLUMNS = 70,
};

static bool Ready;
static uint8_t Bodies[RING_ROWS][3][SECTOR - 16];

static bool tablesAt(const uint8_t* rom, unsigned shift)
{
    unsigned sum = 0, seen = 0;
    for (unsigned c = 0; c < LOGO_COLUMNS; c++)
        sum += rom[COLUMN_BYTES + shift + c];
    for (unsigned k = 0; k < SMALL_FRAME; k++) {
        const uint8_t* p = rom + SMALL_FRAME_SPREAD + shift + 2 * k;
        seen |= 1u << ((p[0] << 8 | p[1]) % SMALL_FRAME);
    }
    return sum == COMPARE_BYTES && seen == (1u << SMALL_FRAME) - 1;
}

/* ECMA-130 Annex B: x^15 + x + 1 from register value 1, least significant bit first. */
static void scrambler(uint8_t* out)
{
    unsigned reg = 1;
    for (unsigned n = 0; n < SECTOR - 12; n++) {
        out[n] = 0;
        for (unsigned bit = 0; bit < 8; bit++) {
            out[n] |= (reg & 1) << bit;
            reg = reg >> 1 | ((reg ^ reg >> 1) & 1) << 14;
        }
    }
}

bool cdbl_ring_init(const uint8_t* rom)
{
    static uint8_t scramble[SECTOR - 12], buffers[3][SECTOR];
    static uint16_t source[COMPARE_BYTES];
    unsigned shift;
    Ready = false;
    if (tablesAt(rom, 0))
        shift = 0;
    else if (tablesAt(rom, 0x10))
        shift = 0x10;
    else
        return false;
    scrambler(scramble);
    /* Where each compared stream byte comes from: its sector and its byte in it. */
    for (unsigned s = 0; s < 3; s++)
        for (unsigned f = 0; f < SECTOR_SMALL_FRAMES; f++)
            for (unsigned k = 0; k < SMALL_FRAME; k++) {
                const uint8_t* q = rom + SMALL_FRAME_SPREAD + shift + 2 * k;
                unsigned p = (SECTOR_SMALL_FRAMES * s + f) * SMALL_FRAME + (q[0] << 8 | q[1]);
                if (p >= COMPARE_START && p < COMPARE_START + COMPARE_BYTES)
                    source[p - COMPARE_START] = (uint16_t)(s << 12 | (SMALL_FRAME * f + k));
            }
    for (unsigned row = 0; row < RING_ROWS; row++) {
        memset(buffers, CLEAR, sizeof buffers);
        unsigned p = 0;
        for (unsigned c = 0; c < LOGO_COLUMNS; c++) {
            unsigned bit = rom[LOGO_BITMAP + shift + 16 * row + c / 8] >> (7 - c % 8) & 1;
            for (unsigned n = rom[COLUMN_BYTES + shift + c]; n; n--, p++) {
                unsigned s = source[p] >> 12, index = source[p] & 0xfff;
                if (index >= 16)
                    buffers[s][index] = bit ? SET : CLEAR;
            }
        }
        /* Raw bytes 16 on that the firmware's re-scramble turns back into the buffer. */
        for (unsigned s = 0; s < 3; s++)
            for (unsigned j = 4; j < SECTOR - 12; j++)
                Bodies[row][s][j - 4] = buffers[s][12 + (j ^ 1)] ^ scramble[j];
    }
    Ready = true;
    return true;
}

static uint8_t bcd(unsigned v)
{
    return (uint8_t)(v / 10 << 4 | v % 10);
}

bool cdbl_ring_sector(uint32_t frame_address, uint8_t* raw)
{
    if (!Ready || frame_address < FIRST_POSITION)
        return false;
    uint32_t offset = frame_address - FIRST_POSITION;
    unsigned row = offset / ZONE_FRAMES, at = offset % ZONE_FRAMES;
    unsigned column = at / COLUMN_FRAMES, s = at % COLUMN_FRAMES;
    if (row >= RING_ROWS || column >= RING_COLUMNS || s >= 3)
        return false;
    static const uint8_t sync[12] = { 0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0 };
    memcpy(raw, sync, 12);
    raw[12] = bcd(frame_address / 4500);
    raw[13] = bcd(frame_address / 75 % 60);
    raw[14] = bcd(frame_address % 75);
    raw[15] = 1;
    memcpy(raw + 16, Bodies[row][s], SECTOR - 16);
    return true;
}
