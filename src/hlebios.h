/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The built-in BIOS, for running discs without a BIOS file. */
#ifndef HLEBIOS_H
#define HLEBIOS_H

#include <stdbool.h>
#include <stdint.h>

struct Sh2;
struct StateMem;

extern bool hleBios;
// Fills the BIOS ROM: its vectors and stubs, zeros elsewhere (an SH-2 running a zero there traps).
void hleBiosRom(uint16_t* rom);
// An illegal instruction at `at`: true when it was the BIOS's (*next: where to go on).
bool hleBiosCall(struct Sh2* c, uint32_t at, uint32_t* next);
void hleBiosState(struct StateMem* sm, bool load);

#endif
