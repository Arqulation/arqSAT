/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The controllers on the SMPC's ports: a C port of Mednafen 1.32.1's ss/input. */
#ifndef ARQSAT_PERIPH_H
#define ARQSAT_PERIPH_H

#include "parts.h"

enum PeriphType {
	PERIPH_NONE,
	PERIPH_PAD,
	PERIPH_3DPAD,
	PERIPH_MOUSE,
	PERIPH_WHEEL,
	PERIPH_MISSION,
	PERIPH_DMISSION,
	PERIPH_GUN,
	PERIPH_KEYBOARD,
	PERIPH_JPKEYBOARD,
};

// A controller's input for the frame, laid out as Mednafen's input data for it (little-endian):
//   PAD:      u16 buttons (set when held): Z, Y, X, R, Up, Down, Left, Right, B, C, A, Start, -, -, -, L.
//   3DPAD:    u16 buttons: Up, Down, Left, Right, B, C, A, Start, Z, Y, X, -, analog mode; then u16 stick X,
//             stick Y (0-65535, 32768 centred), R, L (0-65535).
//   MOUSE:    s16 X motion, s16 Y motion, u8 buttons: left, right, middle, Start.
//   WHEEL:    u16 buttons: Up, Down, -, -, B, C, A, Start, Z, Y, X; u16 wheel (0 left - 65535 right).
//   MISSION:  u32 (24 bits): B, C, A, Start, Z, Y, X, R, -, -, -, L, then autofire switches B, C, A, -,
//   DMISSION  Z, Y, X, R, a 3-bit autofire speed (0-6) and the L switch; then at byte 3, u16 stick X, Y
//             and throttle (0-65535); the dual's left stick's three follow.
//   GUN:      s16 X (0-21472 across the picture), s16 Y (lines), u8: trigger, Start, offscreen shot.
//   KEYBOARD: 144 bits, one per Saturn scancode (Mednafen's US 101-key layout), set when held.
//   JPKEYBOARD: the same, with the Japanese keyboard's keys.
enum { PERIPH_DATA = 32 };

// The players in order: the first SMPC port's (six behind a multitap, else one), then the second's.
void SMPC_SetInput(unsigned port, enum PeriphType type);
void SMPC_SetInputData(unsigned port, const uint8_t data[PERIPH_DATA]);
void SMPC_SetMultitap(unsigned sport, bool enabled);
// 0xRRGGBB, or above 0xFFFFFF for none.
void SMPC_SetCrosshairsColor(unsigned port, uint32_t color);

// For the SMPC (smpc.c): Mednafen's IOPorts[] calls.
void periphInit(void);
uint8_t periphBus(unsigned sport, sscpu_timestamp_t timestamp, uint8_t smpc_out, uint8_t smpc_out_asserted);
void periphPower(unsigned sport);
void periphLineHook(sscpu_timestamp_t timestamp, int32_t out_line, int32_t div, int32_t coord_adj);
sscpu_timestamp_t periphNextEvent(void);
void periphResetTS(void);
void periphEndFrame(struct SatFrame* frame, sscpu_timestamp_t timestamp, bool clock28m);
void periphUpdateInput(int32_t time_elapsed);
void periphStateAction(struct StateMem* sm, bool load);
bool smpcClock28M(void);

#endif
