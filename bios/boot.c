/* Copyright (c) 2026 Magnominus
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Power-on, and booting a disc: IP.BIN to 0x06002000, the first file of the root directory to where
 * IP.BIN says, then IP.BIN's code after its security code. With the intro on, the slave SH-2 checks
 * and loads the disc while it plays. The machine is left as arqSAT's former high-level BIOS left it
 * (after Yabause/Kronos's, Copyright 2006-2007 Theo Berkau). */
#include "kernel.h"

extern uint8_t __bss_start[], __bss_end[];

enum { LOAD_NONE, LOAD_FAILED, LOAD_DONE, LOAD_LATER };
// What the slave made of the disc while the intro played (seen through the cache by both SH-2s).
static int preload;
#define PRELOAD (*(volatile int*) ((uintptr_t) &preload | 0x20000000))

// IP.BIN to 0x06002000 and the first file of the root directory to where IP.BIN says. With lowInUse,
// a file bound for the low work RAM, which still holds the BIOS's variables, is left for later.
static int loadDisc(bool lowInUse)
{
	if (cdAuthenticate() != DISC_SATURN) {
		return LOAD_FAILED;
	}
	uint8_t* const ip = (uint8_t*) 0x26002000;
	if (!cdRead(150, 16, ip, 16 * 2048) || memcmp(ip, "SEGA SEGASATURN ", 16)) {
		return LOAD_FAILED;
	}
	uint32_t sector[512];
	const uint8_t* s = (const uint8_t*) sector;
	if (!cdRead(166, 1, sector, 2048) || !cdRead(150 + le32(s + 0x9C + 2), 1, sector, 2048)) {
		return LOAD_FAILED;
	}
	const uint8_t* rec = s;
	for (unsigned i = 0; i < 2 && rec[0]; i++) {
		rec += rec[0];
	}
	if (rec >= s + 2048 - 34 || !rec[0]) {
		return LOAD_FAILED;
	}
	const uint32_t first = le32(rec + 2), size = le32(rec + 10), at = be32(ip + 0xF0);
	if (lowInUse && (at & 0x07FFFFFF) < 0x00300000 && (at & 0x07FFFFFF) + size > 0x00200000) {
		return LOAD_LATER;
	}
	if (!cdRead(150 + first, (size + 2047) / 2048, (void*) (at | 0x20000000), size)) {
		return LOAD_FAILED;
	}
	return LOAD_DONE;
}

// The slave, while the master plays the intro.
static void slaveLoad(void)
{
	setSr(0xF0);
	cdInit();
	PRELOAD = loadDisc(true);
	for (;;) {
	}
}

static void powerOn(void)
{
	CCR = 0x11;
	BCR1 = 0xA55A03F1;
	BCR2 = 0xA55A00FC;
	WCR = 0xA55A5555;
	MCR = 0xA55A0078;
	RTCSR = 0xA55A0008;
	RTCOR = 0xA55A0036;
	memset(__bss_start, 0, (size_t) (__bss_end - __bss_start));
	VDP2_REG(0x00) = 0x8000;
	kernelInit();
}

// The CD player, which a game leaves for through 0x0600026C: the clock change stops the slave and the
// sound CPU and resets VDP1, VDP2, the SCU and the sound chip (its NMI taken by the BIOS's vectors),
// then the shell comes up as at power-on.
void cdPlayer(void)
{
	setSr(0xF0);
	kernelInit();
	__asm__ volatile("ldc %0, vbr" : : "r"(WRAM));
	SCU_MASK = 0xBFFF;
	changeClock(0);
	powerOn();
	cdReset();
}

void bootMain(void)
{
	powerOn();
	if (biosFlags & 1) {
		cdInit();
		return;
	}
	SLAVE_SP = 0x06002000;
	SLAVE_ENTRY = (uint32_t) slaveLoad;
	smpcCommand(SMPC_SSHON);
	intro();
	while (!PRELOAD) {
	}
	smpcCommand(SMPC_SSHOFF);
}

bool bootDisc(void)
{
	const int preloaded = PRELOAD;
	PRELOAD = LOAD_NONE;
	// (The low work RAM held the BIOS's variables and stack; a game finds it cleared.)
	memset((void*) 0x20200000, 0, 0x100000);
	if (preloaded == LOAD_FAILED || (preloaded != LOAD_DONE && loadDisc(false) != LOAD_DONE)) {
		return false;
	}
	uint8_t* const ip = (uint8_t*) 0x26002000;
	cdFinish();
	kernelInit();
	// The area code backwards in bits 15-12, and bit 11 for a PAL area (A, C or D).
	const unsigned area = smpcArea();
	AREA_FLAGS = (area & 1) << 15 | (area & 2) << 13 | (area & 4) << 11 | (area & 8) << 9 | (area & 8) << 8;
	SLAVE_STACK = be32(ip + 0xEC) ? be32(ip + 0xEC) : 0x06001000;

	// The SCU's bus settings and A-bus interrupt acknowledge.
	SCU_AIACK = 1;
	SCU(0xB0) = 0x1FF01FF0;
	SCU(0xB4) = 0x1FF01FF0;
	SCU(0xB8) = 0x1F;
	SCU(0xC4) = 1;
	// VDP2's color RAM as the BIOS leaves it, every VDP1 command an end, the display on at 320 by 224.
	static const uint16_t cram[16] = { 0x8000, 0x9908, 0xCA94, 0xF39C, 0xFBDE, 0xFB16, 0x9084, 0xF20C,
	                                   0xF106, 0xF18A, 0xB9CE, 0xA14A, 0xE318, 0xEB5A, 0xF39C, 0xFBDE };
	for (unsigned i = 0; i < 16; i++) {
		REG16(VDP2_CRAM + i * 2) = cram[i];
	}
	for (uint32_t i = 0; i < 0x80000; i += 0x20) {
		REG16(VDP1_VRAM + i) = 0x8000;
	}
	// VDP2's registers as the console's BIOS leaves them: one text plane, the display on (pairs of register, value).
	static const uint16_t vdp2[] = { 0x10, 0x0F44, 0x12, 0xFFFF, 0x14, 0xFFFF, 0x16, 0xFFFF, 0x18, 0xFFFF, 0x1A, 0xFFFF,
	                                 0x1C, 0xFFFF, 0x1E, 0xFFFF, 0x20, 0x0001, 0x30, 0x8000, 0x40, 0x0303, 0x42, 0x0303,
	                                 0x78, 0x0001, 0x7C, 0x0001, 0x88, 0x0001, 0x8C, 0x0001, 0xAE, 0x4000, 0xE0, 0x0020,
	                                 0xF8, 0x0007, 0x110, 0x0001, 0x114, 0x0200, 0x116, 0x0200, 0x118, 0x0200 };
	for (unsigned i = 0; i < sizeof vdp2 / 4; i++) {
		VDP2_REG(vdp2[i * 2]) = vdp2[i * 2 + 1];
	}
	VDP2_REG(0x00) = area & 8 ? 0x8020 : 0x8000;

	// The master's on-chip interrupts: the free-running timer's at level 15, every vector set.
	ICR = 0x0001;
	TIER = 0x81;
	IPRA = 0;
	IPRB = 0x0F00;
	VCRA = 0x6061;
	VCRB = 0x6263;
	VCRC = 0x6465;
	VCRD = 0x6600;
	VCRWDT = 0x6869;
	VCRDMA0 = 0x6D;
	VCRDMA1 = 0x6C;
	VCRDIV = 0x6E;
	CCR = 0x11;
	enterGame(0x06002E00, be32(ip + 0xE8) ? be32(ip + 0xE8) : 0x06002000);
	return false;
}
