/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CHEAT_H
#define CHEAT_H

#include <stdbool.h>
#include <stdint.h>

// Action Replay codes, "XXXXXXXX YYYY" each, written into the work RAM as each frame starts: 1 (and 0) the
// word Y at X, 3 Y's low byte, D the next code only while the word at X is Y. The master codes (F, B) are
// taken and do nothing.
void cheatClear(void);
// One or more codes, separated by anything that isn't a hex digit. False (and none of them kept) when one
// isn't understood.
bool cheatAdd(const char* codes);
// Codes written only while the RAM holds was at each of them (or their own values): the game's own words or
// bytes there, so codes made for another version of it change nothing. The codes guarded after each
// cheatGroupStart() are written together, or none of them.
void cheatGroupStart(void);
bool cheatAddGuarded(uint32_t code, uint16_t value, uint16_t was);
void cheatApply(void);
// The widescreen codes for the game with this product code, added guarded. False when there are none.
bool cheatWidescreen(const char* sgid);

#endif
