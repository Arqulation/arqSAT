/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The built-in BIOS: the BIOS's work done in C when an SH-2 runs one of its addresses. Its ROM is
 * zeros (an illegal instruction) apart from the vectors and a stub, so a call or an interrupt into it
 * traps here. Booting loads the disc's IP.BIN and its first file and starts the disc's boot code.
 * Based on Yabause/Kronos's emulated BIOS (sys/bios/src/bios.c and YabauseQuickLoadGame/
 * YabauseSpeedySetup in yabause.c):
 *
 *   Copyright 2006-2007 Theo Berkau (Yabause)
 *
 *   This program is free software; you can redistribute it and/or modify it under the terms of the
 *   GNU General Public License as published by the Free Software Foundation; either version 2 of the
 *   License, or (at your option) any later version.
 *
 * The backup library works on the saves through bup.c. */
#include <stdlib.h>
#include <string.h>

#include "bup.h"
#include "hlebios.h"
#include "parts.h"
#include "sh2.h"
#include "sh2jit.h"

#include "disc.h"

bool hleBios;

enum {
	RESET = 0x500,
	RESET_WAIT = 0x504,
	INT_FIRST = 0x400,
	INT_RETURN = 0x480,
	CLOCK_STUB = 0x7F000,
	CLOCK_WAIT = 0x7F010,
	CLOCK_DONE = 0x7F016,
	IDLE = 0x7F100,
	ROM_CALL = 0x7F200,
};

// By SCU interrupt (vector - 0x40): the SR its handler runs with, and the SCU interrupts it masks
// (BIOS function 0x280 changes them).
static const uint8_t Sh2MasksAtStart[0x20] = {
	0xF0, 0xE0, 0xD0, 0xC0, 0xB0, 0xA0, 0x90, 0x80, 0x80, 0x70, 0x70, 0x70, 0x70, 0x70, 0x70, 0x70,
	0x70, 0x70, 0x70, 0x70, 0x70, 0x70, 0x70, 0x70, 0x70, 0x70, 0x70, 0x70, 0x70, 0x70, 0x70, 0x70,
};
static const uint32_t ScuMasksAtStart[0x20] = {
	0xFFFFFFFF, 0xFFFFFFFE, 0xFFFFFFFC, 0xFFFFFFF8, 0xFFFFFFF0, 0xFFFFFFE0, 0xFFFFFFC0, 0xFFFFFF80,
	0xFFFFFF80, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00,
	0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00,
	0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00,
};
static uint8_t Sh2Masks[0x20];
static uint32_t ScuMasks[0x20];
static uint32_t SlaveStack;

// ---- Memory, as the calling SH-2 sees it

static uint32_t rd8(struct Sh2* c, uint32_t a) { return sh2JitRead8(c, a); }
static uint32_t rd16(struct Sh2* c, uint32_t a) { return sh2JitRead16(c, a); }
static uint32_t rd32(struct Sh2* c, uint32_t a) { return sh2JitRead32(c, a); }
static void wr8(struct Sh2* c, uint32_t a, uint32_t v) { sh2JitWrite8(c, a, v); }
static void wr16(struct Sh2* c, uint32_t a, uint32_t v) { sh2JitWrite16(c, a, v); }
static void wr32(struct Sh2* c, uint32_t a, uint32_t v) { sh2JitWrite32(c, a, v); }

static void scu(struct Sh2* c, uint32_t reg, uint32_t v)
{
	wr32(c, 0x25FE0000 | reg, v);
}

static void push(struct Sh2* c, uint32_t v)
{
	c->R[15] -= 4;
	wr32(c, c->R[15], v);
}

static uint32_t pop(struct Sh2* c)
{
	const uint32_t v = rd32(c, c->R[15]);
	c->R[15] += 4;
	return v;
}

// Loading at boot: straight into the work RAM, out of the SH-2s' caches and compiled code.
static void load(uint32_t a, const uint8_t* p, size_t n)
{
	for (size_t i = 0; i < n; i++, a++) {
		const uint32_t at = a & 0x07FFFFFF;
		uint16_t* ram = at >= 0x06000000 ? WorkRAMH : at >= 0x00200000 && at < 0x00300000 ? WorkRAML : NULL;
		if (!ram) {
			continue;
		}
		if (ram == WorkRAMH) {
			sh2CodeWrite(at, 1);
		} else {
			sh2IcWrite(at);
		}
		ne16_wbo_be8(ram, at & 0xFFFFF, p[i]);
		if (!(i & 15) || !(at & 15)) {
			sh2Purge(at);
		}
	}
}

// ---- The ROM

static void romWord(uint16_t* rom, uint32_t a, uint16_t v)
{
	rom[a >> 1] = v;
}

static void romLong(uint16_t* rom, uint32_t a, uint32_t v)
{
	rom[a >> 1] = v >> 16;
	rom[(a >> 1) + 1] = v;
}

void hleBiosRom(uint16_t* rom)
{
	memset(rom, 0, 524288);
	// Power-on and manual reset: PC and SP.
	romLong(rom, 0x0, RESET);
	romLong(rom, 0x4, 0x06002000);
	romLong(rom, 0x8, RESET);
	romLong(rom, 0xC, 0x06002000);
	// Routines the disc's security code calls through the ROM.
	for (uint32_t a = 0x5E4; a <= 0x5EC; a += 4) {
		romLong(rom, a, ROM_CALL + (a - 0x5E4) / 2);
	}
	// The clock change's SMPC command (r3), waiting on SF before and after; it ends in CLOCK_DONE.
	static const uint16_t clock[] = {
		0xD105,  // mov.l @(sf), r1
		0x6010,  // 1: mov.b @r1, r0
		0xC801,  // tst #1, r0
		0x8BFC,  // bf 1b
		0xE001,  // mov #1, r0
		0x2100,  // mov.b r0, @r1
		0xD203,  // mov.l @(comreg), r2
		0x2230,  // mov.b r3, @r2
		0x6010,  // 2: mov.b @r1, r0 (CLOCK_WAIT)
		0xC801,  // tst #1, r0
		0x8BFC,  // bf 2b
		0x0000,  // CLOCK_DONE
	};
	for (unsigned i = 0; i < sizeof(clock) / sizeof(clock[0]); i++) {
		romWord(rom, CLOCK_STUB + i * 2, clock[i]);
	}
	romLong(rom, CLOCK_STUB + 0x18, 0x20100063);
	romLong(rom, CLOCK_STUB + 0x1C, 0x2010001F);
	// Back to RESET until the drive has read the disc: bra RESET; nop.
	romWord(rom, RESET_WAIT, 0xAFFC);
	romWord(rom, RESET_WAIT + 2, 0x0009);
	// Nowhere to go (no Saturn disc): bra .; nop.
	romWord(rom, IDLE, 0xAFFE);
	romWord(rom, IDLE + 2, 0x0009);
	memcpy(Sh2Masks, Sh2MasksAtStart, sizeof(Sh2Masks));
	memcpy(ScuMasks, ScuMasksAtStart, sizeof(ScuMasks));
	SlaveStack = 0x06001000;
}

// ---- Booting

// A data sector's 2048 bytes at FAD (false when it isn't one).
static bool sector(uint32_t fad, uint8_t* out)
{
	static const uint8_t sync[12] = { 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00 };
	static uint8_t raw[2352 + 96];
	struct Disc* d = CDB_Disc();
	if (!d || fad < 150) {
		return false;
	}
	discReadRaw(d, (int32_t) fad - 150, raw);
	if (memcmp(raw, sync, 12) || (raw[15] != 1 && raw[15] != 2)) {
		return false;
	}
	memcpy(out, raw + (raw[15] == 2 ? 24 : 16), 2048);
	return true;
}

static uint32_t be32(const uint8_t* p)
{
	return (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3];
}

static uint32_t le32(const uint8_t* p)
{
	return (uint32_t) p[3] << 24 | (uint32_t) p[2] << 16 | (uint32_t) p[1] << 8 | p[0];
}

// What the BIOS leaves in the high work RAM: exception vectors (0x06000000 master, 0x06000400 slave),
// handlers at 0x06000600, the BIOS function table, the SCU interrupt handlers at 0x06000A00.
static void workRam(struct Sh2* c)
{
	wr32(c, 0x06000600, 0x002B0009);  // rte; nop
	wr32(c, 0x06000604, 0xE0F0600C);  // mov #0xF0, r0; extu.b r0, r0
	wr32(c, 0x06000608, 0x400E8BFE);  // ldc r0, sr; bf .
	wr32(c, 0x0600060C, 0x00090009);  // nop; nop
	wr32(c, 0x06000610, 0x000B0009);  // rts; nop
	for (uint32_t i = 0; i < 0x200; i += 4) {
		const bool error = i == 0x10 || i == 0x18 || i == 0x24 || i == 0x28;
		wr32(c, 0x06000000 + i, error ? 0x06000604 : 0x06000600);
		wr32(c, 0x06000400 + i, error ? 0x06000604 : 0x06000600);
	}
	for (uint32_t i = 0; i < 0x38; i += 4) {
		wr32(c, 0x06000100 + i, INT_FIRST + i);
	}
	for (uint32_t i = 0; i < 0x40; i += 4) {
		wr32(c, 0x06000140 + i, INT_FIRST + 0x40 + i);
	}
	for (uint32_t i = 0; i < 0x100; i += 4) {
		wr32(c, 0x06000A00 + i, 0x06000610);
	}
	static const uint16_t functions[] = { 0x210, 0x26C, 0x274, 0x280, 0x29C, 0x2DC, 0x300, 0x304, 0x310,
	                                      0x314, 0x320, 0x330, 0x334, 0x340, 0x344, 0x358 };
	for (unsigned i = 0; i < sizeof(functions) / sizeof(functions[0]); i++) {
		wr32(c, 0x06000000 + functions[i], functions[i]);
	}
	// Free work RAM for a disc's boot code (its hook on function 0x2DC goes there).
	wr32(c, 0x06000260, 0x06000D00);
	wr32(c, 0x06000324, 0);
	wr32(c, 0x06000348, 0xFFFFFFFF);
	wr32(c, 0x06000354, 0);
}

// The default handler of an SH-2's vector (BIOS function 0x310 with none).
static uint32_t defaultVector(struct Sh2* c, uint32_t vector)
{
	if (vector == 4 || vector == 6 || vector == 9 || vector == 10) {
		return 0x06000604;
	}
	if (c == &CPU[0] && vector >= 0x40 && vector < 0x4E) {
		return INT_FIRST + (vector - 0x40) * 4;
	}
	if (c == &CPU[0] && vector >= 0x50 && vector < 0x60) {
		return INT_FIRST + (vector - 0x40) * 4;
	}
	return 0x06000600;
}

// The master at power-on: the disc's IP.BIN to 0x06002000 and its first file to where IP.BIN says,
// then IP.BIN's area code (after its security code) run, which goes on to that file. Where the machine isn't as a real BIOS leaves it, it's as Kronos leaves it.
static uint32_t boot(struct Sh2* c)
{
	static uint8_t ip[16 * 2048];
	for (unsigned i = 0; i < 16; i++) {
		if (!sector(150 + i, ip + i * 2048)) {
			return IDLE;
		}
	}
	if (memcmp(ip, "SEGA SEGASATURN ", 16)) {
		return IDLE;
	}
	workRam(c);
	load(0x06002000, ip, sizeof(ip));
	// The first file in the root directory.
	static uint8_t s[2048];
	if (!sector(166, s) || !sector(150 + le32(s + 0x9C + 2), s)) {
		return IDLE;
	}
	const uint8_t* rec = s;
	for (unsigned i = 0; i < 2 && rec[0]; i++) {
		rec += rec[0];
	}
	if (rec >= s + 2048 - 34 || !rec[0]) {
		return IDLE;
	}
	const uint32_t first = le32(rec + 2), size = le32(rec + 10), at = be32(ip + 0xF0);
	for (uint32_t done = 0; done < size; done += 2048) {
		if (!sector(150 + first + done / 2048, s)) {
			break;
		}
		load(at + done, s, size - done < 2048 ? size - done : 2048);
	}
	SlaveStack = be32(ip + 0xEC) ? be32(ip + 0xEC) : 0x06001000;
	CDB_Booted();

	// The SCU's bus settings and A-bus interrupt acknowledge.
	scu(c, 0xA8, 1);
	scu(c, 0xB0, 0x1FF01FF0);
	scu(c, 0xB4, 0x1FF01FF0);
	scu(c, 0xB8, 0x1F);
	scu(c, 0xC4, 1);
	// VDP2 color RAM as the BIOS leaves it, and every VDP1 command an end.
	static const uint16_t cram[16] = { 0x8000, 0x9908, 0xCA94, 0xF39C, 0xFBDE, 0xFB16, 0x9084, 0xF20C,
	                                   0xF106, 0xF18A, 0xB9CE, 0xA14A, 0xE318, 0xEB5A, 0xF39C, 0xFBDE };
	for (unsigned i = 0; i < 16; i++) {
		wr16(c, 0x25F00000 + i * 2, cram[i]);
	}
	for (uint32_t i = 0; i < 0x80000; i += 0x20) {
		wr16(c, 0x25C00000 + i, 0x8000);
	}
	// The display on, 320 by 224.
	wr16(c, 0x25F80000, 0x8000);

	for (unsigned i = 0; i < 15; i++) {
		c->R[i] = 0;
	}
	c->R[15] = be32(ip + 0xE8) ? be32(ip + 0xE8) : 0x06002000;
	c->GBR = 0x25D00000;
	c->VBR = 0x06000000;
	c->MACH = c->MACL = c->PR = 0;
	// The master's bus settings and on-chip interrupts as the console's BIOS leaves them: the
	// free-running timer's at level 15, every vector set.
	c->BSC.BCR1 = (c->BSC.BCR1 & 0x8000) | 0x03F1;
	c->BSC.BCR2 = 0xFC;
	c->BSC.WCR = 0x5555;
	c->BSC.MCR = 0x0078;
	sh2JitWrite32(c, 0xFFFFFFF0, 0xA55A0008);
	sh2JitWrite32(c, 0xFFFFFFF8, 0xA55A0036);
	c->ICR = 0x0001;
	sh2JitWrite8(c, 0xFFFFFE10, 0x81);
	// The cache purged and on.
	sh2JitWrite8(c, 0xFFFFFE92, 0x11);
	c->IPRA = 0;
	c->IPRB = 0x0F00;
	c->VCRA = 0x6061;
	c->VCRB = 0x6263;
	c->VCRC = 0x6465;
	c->VCRD = 0x6600;
	c->VCRWDT = 0x6869;
	c->DMACH[0].VCR = 0x6D;
	c->DMACH[1].VCR = 0x6C;
	c->VCRDIV = 0x6E;
	sh2JitLdcSr(c, 0);
	return 0x06002E00;
}

// The slave when the SMPC turns it on: started at the address the master left at 0x06000250.
static uint32_t slaveStart(struct Sh2* c)
{
	c->BSC.BCR1 = (c->BSC.BCR1 & 0x8000) | 0x03F1;
	c->BSC.BCR2 = 0xFC;
	c->BSC.WCR = 0x5555;
	c->BSC.MCR = 0x0070;
	c->ICR = 0;
	sh2JitWrite8(c, 0xFFFFFE10, 0x80);
	c->IPRA = 0;
	c->IPRB = 0x0F00;
	c->VCRA = 0x6061;
	c->VCRB = 0x6263;
	c->VCRC = 0x6465;
	c->VCRD = 0x6600;
	c->VCRWDT = 0x6869;
	c->DMACH[0].VCR = 0x6D;
	c->DMACH[1].VCR = 0x6C;
	c->VCRDIV = 0x6E;
	c->VBR = 0x06000400;
	c->R[15] = rd32(c, 0x060002AC) ? rd32(c, 0x060002AC) : SlaveStack;
	sh2JitLdcSr(c, c->SR & ~0xF0u);
	const uint32_t entry = rd32(c, 0x06000250);
	return entry ? entry : IDLE;
}

// ---- Interrupts and the system functions

static void setScuMask(struct Sh2* c, uint32_t mask, uint32_t status)
{
	if (c == &CPU[0]) {
		wr32(c, 0x06000348, mask);
		scu(c, 0xA0, mask);
		scu(c, 0xA4, status);
	}
	if (!(status & 0x8000) && c == &CPU[0]) {
		scu(c, 0xA8, 1);
	}
}

// An SCU interrupt: the registers the handler may change saved, the handler run with PR at INT_RETURN.
static uint32_t interrupt(struct Sh2* c, unsigned vector)
{
	const unsigned i = vector - 0x40;
	const uint32_t mask = rd32(c, 0x06000348);
	push(c, c->R[0]);
	push(c, c->R[1]);
	push(c, c->R[2]);
	push(c, c->R[3]);
	push(c, mask);
	push(c, c->R[4]);
	push(c, c->R[5]);
	push(c, c->R[6]);
	push(c, c->R[7]);
	push(c, c->PR);
	push(c, c->GBR);
	wr32(c, 0x06000348, mask | ScuMasks[i]);
	scu(c, 0xA0, mask | ScuMasks[i]);
	sh2JitLdcSr(c, Sh2Masks[i]);
	c->PR = INT_RETURN;
	return rd32(c, 0x06000900 + vector * 4);
}

static uint32_t interruptReturn(struct Sh2* c)
{
	c->GBR = pop(c);
	c->PR = pop(c);
	c->R[7] = pop(c);
	c->R[6] = pop(c);
	c->R[5] = pop(c);
	c->R[4] = pop(c);
	const uint32_t mask = pop(c);
	wr32(c, 0x06000348, mask);
	scu(c, 0xA0, mask);
	c->R[3] = pop(c);
	c->R[2] = pop(c);
	c->R[1] = pop(c);
	c->R[0] = pop(c);
	const uint32_t pc = pop(c);
	sh2JitLdcSr(c, pop(c));
	return pc;
}

// Function 0x320: r4 0 for 320 pixels across (26 MHz), else 352 (28 MHz). The SMPC's command runs as
// SH-2 code (CLOCK_STUB) so its time passes; CLOCK_DONE sets the SCU up again after its reset.
static uint32_t clockChange(struct Sh2* c)
{
	wr32(c, 0x06000324, c->R[4]);
	scu(c, 0xA8, 0);
	scu(c, 0xB8, 0);
	c->R[3] = c->R[4] ? 0x0E : 0x0F;
	return CLOCK_STUB;
}

static uint32_t clockDone(struct Sh2* c)
{
	// SF can clear for a command the game had running, with the clock change still to come.
	if (SMPC_ClockChanging()) {
		return CLOCK_WAIT;
	}
	// A real BIOS hands back at line 56 of the first picture after the change (EXTEN's read latches VCNT).
	rd16(c, 0x25F80002);
	const uint32_t line = rd16(c, 0x25F8000A);
	if (line < 56 || line >= 0x100) {
		return CLOCK_WAIT;
	}
	scu(c, 0x60, 0);
	scu(c, 0x80, 0);
	scu(c, 0xB0, 0x1FF01FF0);
	scu(c, 0xB4, 0x1FF01FF0);
	scu(c, 0xB8, 0x1F);
	scu(c, 0xA8, 1);
	scu(c, 0x90, 0x3FF);
	scu(c, 0x94, 0x1FF);
	scu(c, 0x98, 0);
	const uint32_t mask = rd32(c, 0x06000348);
	scu(c, 0xA0, mask);
	if (!(mask & 0x8000)) {
		scu(c, 0xA8, 1);
	}
	return c->PR;
}

// ---- The backup library (its table at BUP_Init's work area): devices 0 inside, 1 the cartridge

enum { BUP_NON = 1, BUP_UNFORMAT, BUP_WRITE_PROTECT, BUP_NOT_ENOUGH_MEMORY, BUP_NOT_FOUND, BUP_FOUND, BUP_NO_MATCH, BUP_BROKEN };

static uint8_t* device(uint32_t d, size_t* size)
{
	if (d == 0) {
		*size = sizeof(BackupRAM);
		return BackupRAM;
	}
	return d == 1 ? CART_BackupMemory(size) : NULL;
}

static void written(uint32_t d)
{
	if (d == 0) {
		BackupRAM_Dirty = true;
	} else {
		CART_BackupWritten();
	}
}

static void name(struct Sh2* c, uint32_t a, char* out)
{
	for (unsigned i = 0; i < 11; i++) {
		out[i] = rd8(c, a + i);
	}
	out[11] = 0;
}

static void bupInit(struct Sh2* c)
{
	size_t size;
	wr32(c, 0x06000354, c->R[5]);
	for (unsigned i = 0; i < 12; i++) {
		wr32(c, c->R[5] + i * 4, 0x380 + i * 4);
	}
	const bool cart = CART_BackupMemory(&size) != NULL;
	wr16(c, c->R[6] + 0, 1);
	wr16(c, c->R[6] + 2, 1);
	wr16(c, c->R[6] + 4, cart ? 2 : 0);
	wr16(c, c->R[6] + 6, cart ? 1 : 0);
	wr16(c, c->R[6] + 8, 0);
	wr16(c, c->R[6] + 10, 0);
}

// r0 for a function on device r4 when there's no such device or it's unformatted (else 0, mem set).
static uint32_t ready(struct Sh2* c, uint8_t** mem, size_t* size)
{
	*mem = device(c->R[4], size);
	if (!*mem) {
		return BUP_NON;
	}
	return bupFormatted(*mem, *size) ? 0 : BUP_UNFORMAT;
}

static uint32_t bupStat(struct Sh2* c)
{
	uint8_t* mem;
	size_t size;
	const uint32_t r = ready(c, &mem, &size);
	if (r) {
		return r;
	}
	const unsigned bs = bupBlockSize(size), room = bupFreeBlocks(mem, size);
	const int32_t bytes = (int32_t) ((bs - 6) * room) - 30;
	wr32(c, c->R[6] + 0x00, size);
	wr32(c, c->R[6] + 0x04, size / bs);
	wr32(c, c->R[6] + 0x08, bs);
	wr32(c, c->R[6] + 0x0C, bytes > 0 ? bytes : 0);
	wr32(c, c->R[6] + 0x10, room);
	wr32(c, c->R[6] + 0x14, room / bupBlocksFor(size, c->R[5]));
	return 0;
}

// r5: a BupDir (name 0x00, comment 0x0C, language 0x17, date 0x18, size 0x1C); r6 the data; r7
// nonzero: an existing save isn't written over.
static uint32_t bupWrite(struct Sh2* c)
{
	uint8_t* mem;
	size_t size;
	const uint32_t r = ready(c, &mem, &size);
	if (r) {
		return r;
	}
	struct BupFile f = { .language = rd8(c, c->R[5] + 0x17), .date = rd32(c, c->R[5] + 0x18), .size = rd32(c, c->R[5] + 0x1C) };
	name(c, c->R[5], f.name);
	for (unsigned i = 0; i < 10; i++) {
		f.comment[i] = rd8(c, c->R[5] + 0x0C + i);
	}
	const unsigned old = bupFind(mem, size, f.name, 2);
	if (old && c->R[7]) {
		return BUP_FOUND;
	}
	unsigned room = bupFreeBlocks(mem, size);
	if (old) {
		struct BupFile was;
		if (bupRead(mem, size, old, &was)) {
			room += was.blocks;
		}
		free(was.data);
	}
	if (f.size >= size || bupBlocksFor(size, f.size) > room || !(f.data = malloc(f.size + 1))) {
		return BUP_NOT_ENOUGH_MEMORY;
	}
	for (uint32_t i = 0; i < f.size; i++) {
		f.data[i] = rd8(c, c->R[6] + i);
	}
	if (old) {
		bupDelete(mem, size, old);
	}
	const bool ok = bupAdd(mem, size, &f);
	free(f.data);
	written(c->R[4]);
	return ok ? 0 : BUP_BROKEN;
}

// Read (r6: where to), or Verify (r6: what to compare).
static uint32_t bupRead2(struct Sh2* c, bool verify)
{
	uint8_t* mem;
	size_t size;
	const uint32_t r = ready(c, &mem, &size);
	if (r) {
		return r;
	}
	char n[12];
	name(c, c->R[5], n);
	const unsigned block = bupFind(mem, size, n, 2);
	struct BupFile f;
	if (!block) {
		return BUP_NOT_FOUND;
	}
	if (!bupRead(mem, size, block, &f)) {
		return BUP_BROKEN;
	}
	uint32_t result = 0;
	for (uint32_t i = 0; i < f.size; i++) {
		if (!verify) {
			wr8(c, c->R[6] + i, f.data[i]);
		} else if (rd8(c, c->R[6] + i) != f.data[i]) {
			result = BUP_NO_MATCH;
			break;
		}
	}
	free(f.data);
	return result;
}

static uint32_t bupDelete2(struct Sh2* c)
{
	uint8_t* mem;
	size_t size;
	const uint32_t r = ready(c, &mem, &size);
	if (r) {
		return r;
	}
	char n[12];
	name(c, c->R[5], n);
	const unsigned block = bupFind(mem, size, n, 2);
	if (!block) {
		return BUP_NOT_FOUND;
	}
	bupDelete(mem, size, block);
	written(c->R[4]);
	return 0;
}

// r5 the names' start, r6 how many BupDirs fit at r7: how many saves (minus that when they don't fit).
static uint32_t bupDir(struct Sh2* c)
{
	uint8_t* mem;
	size_t size;
	if (ready(c, &mem, &size)) {
		return 0;
	}
	char n[12];
	name(c, c->R[5], n);
	int32_t count = 0;
	for (unsigned b = bupFind(mem, size, n, 2); b; b = bupFind(mem, size, n, b + 1)) {
		count++;
	}
	if ((uint32_t) count > c->R[6]) {
		return (uint32_t) -count;
	}
	uint32_t at = c->R[7];
	for (unsigned b = bupFind(mem, size, n, 2); b; b = bupFind(mem, size, n, b + 1), at += 0x24) {
		struct BupFile f;
		const bool ok = bupRead(mem, size, b, &f);
		for (unsigned i = 0; i < 11; i++) {
			wr8(c, at + i, f.name[i]);
		}
		wr8(c, at + 0x0B, 0);
		for (unsigned i = 0; i < 10; i++) {
			wr8(c, at + 0x0C + i, f.comment[i]);
		}
		wr8(c, at + 0x16, 0);
		wr8(c, at + 0x17, f.language);
		wr32(c, at + 0x18, f.date);
		wr32(c, at + 0x1C, f.size);
		wr16(c, at + 0x20, ok ? f.blocks : bupBlocksFor(size, f.size));
		free(f.data);
	}
	return count;
}

// Dates are minutes from 1980; a BupDate is year (from 1980), month, day, hour, minute, weekday.
static bool leap(unsigned y)
{
	return !(y % 4) && (y % 100 || !(y % 400));
}

static const uint16_t DaysBefore[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };

static void bupGetDate(struct Sh2* c)
{
	const uint32_t minutes = c->R[4];
	uint32_t days = minutes / 1440;
	const uint32_t a = c->R[5];
	wr8(c, a + 3, minutes % 1440 / 60);
	wr8(c, a + 4, minutes % 60);
	wr8(c, a + 5, (days + 2) % 7);
	unsigned y = 1980;
	while (days >= (leap(y) ? 366u : 365u)) {
		days -= leap(y) ? 366 : 365;
		y++;
	}
	unsigned m = 11;
	while (DaysBefore[m] + (uint32_t) (m >= 2 && leap(y)) > days) {
		m--;
	}
	wr8(c, a, y - 1980);
	wr8(c, a + 1, m + 1);
	wr8(c, a + 2, days - DaysBefore[m] - (m >= 2 && leap(y)) + 1);
}

static uint32_t bupSetDate(struct Sh2* c)
{
	const uint32_t a = c->R[4];
	const unsigned year = 1980 + rd8(c, a), month = rd8(c, a + 1), day = rd8(c, a + 2);
	uint32_t days = 0;
	for (unsigned y = 1980; y < year; y++) {
		days += leap(y) ? 366 : 365;
	}
	if (month >= 1 && month <= 12) {
		days += DaysBefore[month - 1] + (month > 2 && leap(year));
	}
	days += day ? day - 1 : 0;
	return days * 1440 + rd8(c, a + 3) * 60 + rd8(c, a + 4);
}

static uint32_t bup(struct Sh2* c, uint32_t at)
{
	uint8_t* mem;
	size_t size;
	switch (at) {
	case 0x384:  // BUP_SelPart
		return device(c->R[4], &size) ? 0 : BUP_NON;
	case 0x388:  // BUP_Format
		if (!(mem = device(c->R[4], &size))) {
			return BUP_NON;
		}
		bupFormat(mem, size);
		written(c->R[4]);
		return 0;
	case 0x38C:
		return bupStat(c);
	case 0x390:
		return bupWrite(c);
	case 0x394:
		return bupRead2(c, false);
	case 0x398:
		return bupDelete2(c);
	case 0x39C:
		return bupDir(c);
	case 0x3A0:
		return bupRead2(c, true);
	case 0x3A4:
		bupGetDate(c);
		return c->R[0];
	case 0x3A8:
		return bupSetDate(c);
	default:
		return 0;
	}
}

// ---- The calls

bool hleBiosCall(struct Sh2* c, uint32_t at, uint32_t* next)
{
	if (at & 0x07F00000) {
		return false;
	}
	at &= 0x7FFFF;
	c->park_ops++;
	*next = c->PR;
	switch (at) {
	case RESET:
		*next = c != &CPU[0] ? slaveStart(c) : CDB_Ready() ? boot(c) : RESET_WAIT;
		return true;
	case CLOCK_DONE:
		*next = clockDone(c);
		return true;
	case 0x210:  // power-on memory clear
	case 0x26C:  // the CD player
	case 0x274:  // MPEG card check
	case 0x29C:  // CD init
	case 0x2DC:
	case ROM_CALL:
	case ROM_CALL + 2:
	case ROM_CALL + 4:
		return true;
	case 0x280:  // r4: 0x20 SCU interrupts' SR (bits 16-23) and masks (low 16, the top half from bit 15)
		for (unsigned i = 0; i < 0x20; i++) {
			const uint32_t v = rd32(c, c->R[4] + i * 4);
			Sh2Masks[i] = v >> 16;
			ScuMasks[i] = v & 0x8000 ? v | 0xFFFF0000 : v & 0xFFFF;
		}
		return true;
	case 0x300:  // the SCU interrupt r4's handler: r5 (0: none)
		wr32(c, 0x06000900 + c->R[4] * 4, c->R[5] ? c->R[5] : 0x06000610);
		return true;
	case 0x304:
		c->R[0] = rd32(c, 0x06000900 + c->R[4] * 4);
		return true;
	case 0x310:  // the SH-2 vector r4's handler: r5 (0: the BIOS's)
		wr32(c, c->VBR + c->R[4] * 4, c->R[5] ? c->R[5] : defaultVector(c, c->R[4]));
		return true;
	case 0x314:
		c->R[0] = rd32(c, c->VBR + c->R[4] * 4);
		return true;
	case 0x320:
		*next = clockChange(c);
		return true;
	case 0x330: {  // semaphore r4 taken: r0 1 when it was free
		const uint32_t s = rd8(c, 0x06000B00 + c->R[4]);
		c->R[0] = !s;
		wr8(c, 0x06000B00 + c->R[4], s | 0x80);
		return true;
	}
	case 0x334:
		wr8(c, 0x06000B00 + c->R[4], 0);
		return true;
	case 0x340:  // the SCU interrupt mask: r4
		setScuMask(c, c->R[4], c->R[4]);
		return true;
	case 0x344:  // the mask ANDed with r4, ORed with r5
		setScuMask(c, (rd32(c, 0x06000348) & c->R[4]) | c->R[5], (uint32_t) (int32_t) (int16_t) c->R[4]);
		return true;
	case 0x358:
		bupInit(c);
		return true;
	case INT_RETURN:
		*next = interruptReturn(c);
		return true;
	default:
		break;
	}
	if (at >= 0x380 && at <= 0x3AC) {
		c->R[0] = bup(c, at);
		return true;
	}
	if (at >= INT_FIRST && at < INT_RETURN && (at < INT_FIRST + 0x38 || at >= INT_FIRST + 0x40)) {
		*next = interrupt(c, 0x40 + (at - INT_FIRST) / 4);
		return true;
	}
	return false;
}

void hleBiosState(struct StateMem* sm, bool load)
{
	STATE_VAR(sm, load, Sh2Masks);
	STATE_VAR(sm, load, ScuMasks);
	STATE_VAR(sm, load, SlaveStack);
}
