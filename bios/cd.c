/* Copyright (c) 2026 Magnominus
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The CD block through its documented commands: the disc's kind, and sectors read into memory. It
 * keeps nothing in memory of its own, so a disc's file can be loaded anywhere. */
#include "kernel.h"

#define CD_DATA REG32(0x25818000)
#define CD_HIRQ REG16(0x25890008)
#define CD_CR(n) REG16(0x25890018 + (n) * 4)

enum { CMOK = 0x0001, DRDY = 0x0002, ESEL = 0x0040, EHST = 0x0080, EFLS = 0x0200, DCHG = 0x0020 };
enum { STATUS_REJECT = 0xFF, STATUS_WAIT = 0x80, STATE_BUSY = 0x00, STATE_OPEN = 0x06, STATE_NODISC = 0x07 };

// VDP2's vertical blank (the display must be on), read from TVSTAT so the H and V counters are never
// latched: a game finds them as at power-on.
static bool blank(void)
{
	return VDP2_REG(0x04) & 0x0008;
}

// A picture's worth of time passing.
static void frame(void)
{
	while (blank()) {
	}
	while (!blank()) {
	}
}

// HIRQ's bits in flags set, within frames pictures (false: not).
static bool await(uint16_t flags, unsigned frames)
{
	bool was = blank();
	for (;;) {
		if ((CD_HIRQ & flags) == flags) {
			return true;
		}
		const bool now = blank();
		if (now && !was && !frames--) {
			return false;
		}
		was = now;
	}
}

// A command, its results in r (false: not answered, or rejected), then HIRQ's bits in wait.
static bool command(uint16_t c1, uint16_t c2, uint16_t c3, uint16_t c4, uint16_t* r, uint16_t wait)
{
	if (!await(CMOK, 60)) {
		return false;
	}
	CD_HIRQ = (uint16_t) ~(CMOK | wait);
	CD_CR(0) = c1;
	CD_CR(1) = c2;
	CD_CR(2) = c3;
	CD_CR(3) = c4;
	if (!await(CMOK, 60)) {
		return false;
	}
	for (unsigned i = 0; i < 4; i++) {
		r[i] = CD_CR(i);
	}
	if (r[0] >> 8 == STATUS_REJECT) {
		return false;
	}
	return !wait || await(wait, 600);
}

static unsigned state(void)
{
	uint16_t r[4];
	return command(0x0000, 0, 0, 0, r, 0) ? (r[0] >> 8) & 0x0F : STATE_BUSY;
}

void cdInit(void)
{
	uint16_t r[4];
	await(CMOK, 600);
	command(0x0600, 0, 0, 0, r, 0);
}

// The CD block reset as at power-on, for after a game, which leaves its buffers and filters as it likes.
void cdReset(void)
{
	uint16_t r[4];
	cdInit();
	command(0x0401, 0, 0, 0, r, 0);
	await(CMOK, 600);
}

// The disc's kind, once the drive has settled (DISC_NONE with no disc or the tray open).
int cdAuthenticate(void)
{
	uint16_t r[4];
	for (unsigned frames = 0;; frames++) {
		const unsigned s = state();
		if (s == STATE_OPEN || s == STATE_NODISC) {
			return DISC_NONE;
		}
		if (s != STATE_BUSY && s != 0x0F) {
			break;
		}
		if (frames == 60 * 20) {
			return DISC_NONE;
		}
		frame();
	}
	if (!command(0xE000, 0, 0, 0, r, EFLS)) {
		return DISC_NONE;
	}
	for (unsigned tries = 0; tries < 600; tries++) {
		if (command(0xE100, 0, 0, 0, r, 0) && r[0] >> 8 != STATUS_REJECT) {
			const unsigned kind = r[1] & 0xFF;
			return kind == 4 ? DISC_SATURN : kind == 1 ? DISC_AUDIO : kind ? DISC_DATA : DISC_NONE;
		}
		frame();
	}
	return DISC_NONE;
}

// count sectors from fad, their first `bytes` bytes to `to` (a cache-through address).
bool cdRead(uint32_t fad, uint32_t count, void* to, uint32_t bytes)
{
	uint16_t r[4];
	uint8_t* out = to;
	command(0x0600, 0, 0, 0, r, 0);
	if (!command(0x48FC, 0, 0, 0, r, ESEL) || !command(0x3000, 0, 0x0000, 0, r, ESEL) ||
	    !command(0x6000, 0xFF00, 0, 0, r, ESEL) ||
	    !command(0x1080 | (fad >> 16), fad, 0x0080 | (count >> 16), count, r, 0)) {
		return false;
	}
	for (uint32_t got = 0; got < count;) {
		unsigned waited = 0;
		uint32_t ready = 0;
		while (!ready) {
			if (!command(0x5100, 0, 0x0000, 0, r, 0)) {
				return false;
			}
			ready = r[3];
			if (!ready) {
				if (++waited == 60 * 10) {
					return false;
				}
				frame();
			}
		}
		if (ready > count - got) {
			ready = count - got;
		}
		if (!command(0x6300, 0, 0x0000, ready, r, DRDY)) {
			return false;
		}
		for (uint32_t i = 0; i < ready * 512; i++) {
			const uint32_t w = CD_DATA;
			if (bytes >= 4) {
				*(volatile uint32_t*) out = w;
				out += 4;
				bytes -= 4;
			} else {
				for (unsigned b = 0; b < bytes; b++) {
					out[b] = w >> (24 - b * 8);
				}
				bytes = 0;
			}
		}
		if (!command(0x0600, 0, 0, 0, r, EHST)) {
			return false;
		}
		got += ready;
	}
	return true;
}

// ---- An audio CD, for the shell

// The disc's table of contents: toc[t - 1] track t's control and address (the top byte) over its
// start, toc[99] and toc[100] the first and last tracks' numbers in bits 23-16, toc[101] the lead-out.
bool cdToc(uint32_t* toc)
{
	uint16_t r[4];
	if (!command(0x0200, 0, 0, 0, r, DRDY)) {
		return false;
	}
	for (unsigned i = 0; i < 102; i++) {
		toc[i] = CD_DATA;
	}
	return command(0x0600, 0, 0, 0, r, 0);
}

// Tracks first to last, played once from first's start.
bool cdPlay(unsigned first, unsigned last)
{
	uint16_t r[4];
	return command(0x1000, (uint16_t) (first << 8 | 1), 0x0000, (uint16_t) (last << 8 | 99), r, 0);
}

// The pickup held where it is, and on from there.
bool cdPause(void)
{
	uint16_t r[4];
	return command(0x11FF, 0xFFFF, 0, 0, r, 0);
}

bool cdResume(void)
{
	uint16_t r[4];
	return command(0x10FF, 0xFFFF, 0xFFFF, 0xFFFF, r, 0);
}

bool cdStop(void)
{
	uint16_t r[4];
	return command(0x1100, 0x0000, 0, 0, r, 0);
}

// What the drive is doing (CD_BUSY when it doesn't answer), the track under the pickup and where it is.
unsigned cdStatus(unsigned* track, uint32_t* fad)
{
	uint16_t r[4];
	if (!command(0x0000, 0, 0, 0, r, 0)) {
		return CD_BUSY;
	}
	*track = r[1] & 0xFF;
	*fad = (uint32_t) (r[2] & 0xFF) << 16 | r[3];
	return (r[0] >> 8) & 0x0F;
}

// The CD block as a game finds it after the BIOS: reset (its connections, filters and buffers as at
// power-on, the disc still known), the disc change seen.
void cdFinish(void)
{
	uint16_t r[4];
	command(0x0600, 0, 0, 0, r, 0);
	command(0x0401, 0xFFFF, 0, 0xFFFF, r, ESEL | EHST);
	await(CMOK, 60);
	CD_HIRQ = (uint16_t) ~DCHG;
}
