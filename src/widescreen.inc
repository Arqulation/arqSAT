/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Widescreen codes by product code: Action Replay codes that draw a game's 3D a quarter narrower, for a
 * picture shown at 16:9. A game's codes are written only over its own values there (was: the word, or for
 * a byte the byte), all of them together, so another version of the game is left as it is. */

enum { WIDESCREEN_CODES = 8 };

static const struct {
	const char* sgid;
	struct {
		uint32_t code;
		uint16_t value, was;
	} codes[WIDESCREEN_CODES];
} Widescreen[] = {
	{ "MK-81009", { { 0x16026974, 0x0083, 0x00AF } } },
	{ "MK-81014", { { 0x160288E2, 0x2CA0, 0x2AAC } } },
	{ "MK-081066", { { 0x36006D65, 0x0000, 0x0001 }, { 0x36006D66, 0x00C0, 0x0000 } } },
	{ "MK-81078", { { 0x360158EE, 0x007A, 0x00A3 }, { 0x3601C511, 0x0000, 0x0048 }, { 0x3601C512, 0x0002, 0x0000 } } },
	{ "MK-81207", { { 0x3601013D, 0x0000, 0x0001 }, { 0x3601013E, 0x00CC, 0x0010 } } },
	{ "T-13205H", { { 0x36085E41, 0x0000, 0x0001 }, { 0x36085E42, 0x00C0, 0x0000 } } },
	{ "T-16607G", { { 0x16013E78, 0x0000, 0x0001 }, { 0x16013E7A, 0xBF00, 0x0000 } } },
	{ "T-9111G", { { 0x160970EE, 0x00C0, 0x0100 } } },
};
