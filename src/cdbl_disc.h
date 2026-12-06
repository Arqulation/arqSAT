/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * What the low-level CD block's drive takes from the disc, and its board's interface (cdb_lle.c). */
#ifndef CDBL_DISC_H
#define CDBL_DISC_H

#include <stdbool.h>
#include <stdint.h>

/* The disc's tracks, by first frame address and control/ADR byte, and its lead-out. */
typedef struct {
    unsigned count;
    uint32_t start[99];
    uint8_t control[99];
    uint32_t lead_out;
} CdblTracks;
extern CdblTracks cdbl_tracks;

/* The disc's 2352 raw bytes and its 96 subcode symbols (P..W, Q in bit 6) at a frame address; false
 * where it holds none. */
bool cdbl_disc_sector(uint32_t frame_address, uint8_t* raw);
bool cdbl_disc_subcode(uint32_t frame_address, uint8_t* symbols);
/* An audio sector the interface chip sends on toward the sound chip. */
void cdbl_disc_audio(const uint8_t* raw);

/* Disc authentication's ring, built from the firmware's tables; false for a dump without them. */
bool cdbl_ring_init(const uint8_t* rom);
bool cdbl_ring_sector(uint32_t frame_address, uint8_t* raw);

void cdbl_init(const uint8_t* rom);
void cdbl_power(void);
void cdbl_reset(void);
void cdbl_run_until(uint64_t end);
void cdbl_loaded(void);
void cdbl_drive_set_tray(bool open);
void cdbl_drive_set_disc(bool in);
bool cdbl_drive_tray_open(void);
void cdbl_drive_forget_subcode(void);
void cdbl_host_command(const uint16_t cr[4]);
uint16_t cdbl_host_response_word(unsigned index);
uint16_t cdbl_host_flags(void);
void cdbl_host_clear_flags(uint16_t keep);
bool cdbl_host_write(uint16_t word);
bool cdbl_host_read(uint16_t* word);

#endif
