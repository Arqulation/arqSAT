/* Copyright (c) 2026 Magnominus
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The work RAM a game finds, the slave's start, and the functions games call through the table at
 * 0x06000200. The table's layout and what each function does follow arqSAT's built-in BIOS
 * (src/hlebios.c), itself after Yabause/Kronos's emulated BIOS (Copyright 2006-2007 Theo Berkau,
 * GPL-2.0-or-later). */
#include "kernel.h"

static bool master(void)
{
	return !(BCR1 & 0x8000);
}

// By SCU interrupt (vector - 0x40): the SR its handler runs with, and the SCU interrupts it masks.
static const uint8_t sh2MasksAtStart[0x20] = {
	0xF0, 0xE0, 0xD0, 0xC0, 0xB0, 0xA0, 0x90, 0x80, 0x80, 0x70, 0x70, 0x70, 0x70, 0x70, 0x70, 0x70,
	0x70, 0x70, 0x70, 0x70, 0x70, 0x70, 0x70, 0x70, 0x70, 0x70, 0x70, 0x70, 0x70, 0x70, 0x70, 0x70,
};
static const uint32_t scuMasksAtStart[0x20] = {
	0xFFFFFFFF, 0xFFFFFFFE, 0xFFFFFFFC, 0xFFFFFFF8, 0xFFFFFFF0, 0xFFFFFFE0, 0xFFFFFFC0, 0xFFFFFF80,
	0xFFFFFF80, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00,
	0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00,
	0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00, 0xFFFFFE00,
};

// ---- The functions

static void doNothing(void)
{
}

// 0x280: r4 0x20 words, the SCU interrupts' SR (bits 16-23) and masks (low 16, the top half from bit 15).
static void setPriorities(const uint32_t* table)
{
	for (unsigned i = 0; i < 0x20; i++) {
		const uint32_t v = table[i];
		SH2_MASKS[i] = v >> 16;
		SCU_MASKS[i] = v & 0x8000 ? v | 0xFFFF0000 : v & 0xFFFF;
	}
}

// 0x300 and 0x304: the handler of SCU interrupt vector (0 for none).
static void setScuHandler(uint32_t vector, uint32_t handler)
{
	REG32(HANDLERS + vector * 4) = handler ? handler : DEFAULT_RTS;
}

static uint32_t getScuHandler(uint32_t vector)
{
	return REG32(HANDLERS + vector * 4);
}

// The BIOS's handler of an SH-2 vector.
static uint32_t defaultVector(uint32_t vector)
{
	if (vector == 4 || vector == 6 || vector == 9 || vector == 10) {
		return DEFAULT_ERROR;
	}
	if (master() && ((vector >= 0x40 && vector < 0x4E) || (vector >= 0x50 && vector < 0x60))) {
		return (uint32_t) interruptStubs + (vector - 0x40) * 8;
	}
	return DEFAULT_RTE;
}

// 0x310 and 0x314: the calling SH-2's vector (0: the BIOS's handler).
static void setVector(uint32_t vector, uint32_t handler)
{
	REG32(getVbr() + vector * 4) = handler ? handler : defaultVector(vector);
}

static uint32_t getVector(uint32_t vector)
{
	return REG32(getVbr() + vector * 4);
}

void smpcCommand(uint8_t command)
{
	while (SMPC_SF & 1) {
	}
	SMPC_SF = 1;
	SMPC_COMREG = command;
	while (SMPC_SF & 1) {
	}
}

// 0x320: r4 0 for 320 pixels across (26 MHz), else 352 (28 MHz). Back at line 56 of a picture once the
// SMPC has changed it, with the SCU set up again after its reset.
static void changeClock(uint32_t mode)
{
	CLOCK_MODE = mode;
	SCU_AIACK = 0;
	SCU(0xB8) = 0;
	smpcCommand(mode ? SMPC_CKCHG352 : SMPC_CKCHG320);
	for (;;) {
		(void) VDP2_REG(0x02);
		const uint16_t line = VDP2_REG(0x0A);
		if (line >= 56 && line < 0x100) {
			break;
		}
	}
	SCU(0x60) = 0;
	SCU(0x80) = 0;
	SCU(0xB0) = 0x1FF01FF0;
	SCU(0xB4) = 0x1FF01FF0;
	SCU(0xB8) = 0x1F;
	SCU_AIACK = 1;
	SCU(0x90) = 0x3FF;
	SCU(0x94) = 0x1FF;
	SCU(0x98) = 0;
	const uint32_t mask = SCU_MASK;
	SCU_IMS = mask;
	if (!(mask & 0x8000)) {
		SCU_AIACK = 1;
	}
}

// 0x330: semaphore n taken, 1 when it was free.
static uint32_t takeSemaphore(uint32_t n)
{
	uint32_t free;
	__asm__ volatile("tas.b @%1\n\tmovt %0" : "=r"(free) : "r"(SEMAPHORES + n) : "t", "memory");
	return free;
}

// 0x334
static void clearSemaphore(uint32_t n)
{
	REG8(SEMAPHORES + n) = 0;
}

static void setMask(uint32_t mask, uint32_t status)
{
	if (!master()) {
		return;
	}
	SCU_MASK = mask;
	SCU_IMS = mask;
	SCU_IST = status;
	if (!(status & 0x8000)) {
		SCU_AIACK = 1;
	}
}

// 0x340: the SCU interrupt mask.
static void setScuMask(uint32_t mask)
{
	setMask(mask, mask);
}

// 0x344: the mask ANDed with r4, ORed with r5.
static void changeScuMask(uint32_t and, uint32_t or)
{
	setMask((SCU_MASK & and) | or, (uint32_t) (int32_t) (int16_t) and);
}

// ---- The work RAM

static void setFunction(uint32_t at, void (*f)(void))
{
	FUNCTION(at) = (uint32_t) f;
}

void kernelInit(void)
{
	static const uint32_t defaults[] = {
		0x002B0009,  // rte; nop
		0xE0F0600C,  // mov #0xF0, r0; extu.b r0, r0
		0x400E8BFE,  // ldc r0, sr; bf .
		0x00090009,  // nop; nop
		0x000B0009,  // rts; nop
	};
	for (unsigned i = 0; i < 5; i++) {
		REG32(WRAM_THROUGH + 0x600 + i * 4) = defaults[i];
	}
	for (uint32_t i = 0; i < 0x200; i += 4) {
		const bool error = i == 0x10 || i == 0x18 || i == 0x24 || i == 0x28;
		REG32(WRAM_THROUGH + i) = error ? DEFAULT_ERROR : DEFAULT_RTE;
		REG32(WRAM_THROUGH + 0x400 + i) = error ? DEFAULT_ERROR : DEFAULT_RTE;
	}
	for (uint32_t v = 0x40; v < 0x60; v++) {
		if (v < 0x4E || v >= 0x50) {
			REG32(WRAM_THROUGH + v * 4) = (uint32_t) interruptStubs + (v - 0x40) * 8;
		}
	}
	for (uint32_t i = 0x200; i < 0x400; i += 4) {
		REG32(WRAM_THROUGH + i) = 0;
	}
	for (uint32_t i = 0; i < 0x100; i += 4) {
		REG32(WRAM_THROUGH + 0xA00 + i) = DEFAULT_RTS;
	}
	for (uint32_t i = 0; i < 0x20; i += 4) {
		REG32(SEMAPHORES + i) = 0;
	}
	setFunction(0x210, doNothing);  // power-on memory clear
	setFunction(0x26C, doNothing);  // the CD player
	setFunction(0x274, doNothing);  // MPEG card check
	setFunction(0x280, (void (*)(void)) setPriorities);
	setFunction(0x29C, doNothing);  // CD init
	setFunction(0x2DC, doNothing);
	setFunction(0x300, (void (*)(void)) setScuHandler);
	setFunction(0x304, (void (*)(void)) getScuHandler);
	setFunction(0x310, (void (*)(void)) setVector);
	setFunction(0x314, (void (*)(void)) getVector);
	setFunction(0x320, (void (*)(void)) changeClock);
	setFunction(0x330, (void (*)(void)) takeSemaphore);
	setFunction(0x334, (void (*)(void)) clearSemaphore);
	setFunction(0x340, (void (*)(void)) setScuMask);
	setFunction(0x344, (void (*)(void)) changeScuMask);
	setFunction(0x358, (void (*)(void)) bupInit);
	FREE_RAM = WRAM + 0xD00;
	REG32(WRAM + 0x348) = 0xFFFFFFFF;
	for (unsigned i = 0; i < 0x20; i++) {
		SH2_MASKS[i] = sh2MasksAtStart[i];
		SCU_MASKS[i] = scuMasksAtStart[i];
	}
	SLAVE_STACK = 0x06001000;
}

// The slave when the SMPC turns it on: started at the address the master left at 0x06000250.
uint32_t slaveMain(void)
{
	BCR1 = 0xA55A03F1;
	BCR2 = 0xA55A00FC;
	WCR = 0xA55A5555;
	MCR = 0xA55A0070;
	ICR = 0;
	TIER = 0x80;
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
	__asm__ volatile("ldc %0, vbr" : : "r"(WRAM + 0x400));
	return SLAVE_ENTRY;
}
