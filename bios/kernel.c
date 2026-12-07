/* Copyright (c) 2026 Magnominus
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The work RAM a game finds, the slave's start, and the functions games call through the table at
 * 0x06000200. The table's layout and what each function does follow arqSAT's former high-level BIOS,
 * itself after Yabause/Kronos's emulated BIOS (Copyright 2006-2007 Theo Berkau, GPL-2.0-or-later). */
#include "kernel.h"

static bool master(void)
{
	return !(BCR1 & 0x8000);
}

// By SCU interrupt (vector - 0x40): the SR its handler runs with, and the SCU interrupts it masks.
static const uint32_t prioritiesAtStart[0x20] = {
	0x00F0FFFF, 0x00E0FFFE, 0x00D0FFFC, 0x00C0FFF8, 0x00B0FFF0, 0x00A0FFE0, 0x0090FFC0, 0x0080FF80,
	0x0080FF80, 0x0070FE00, 0x0070FE00, 0x0070FE00, 0x0070FE00, 0x0070FE00, 0x0070FE00, 0x0070FE00,
	0x0070FE00, 0x0070FE00, 0x0070FE00, 0x0070FE00, 0x0070FE00, 0x0070FE00, 0x0070FE00, 0x0070FE00,
	0x0070FE00, 0x0070FE00, 0x0070FE00, 0x0070FE00, 0x0070FE00, 0x0070FE00, 0x0070FE00, 0x0070FE00,
};

// ---- The functions

static void doNothing(void)
{
}

// 0x280: r4 0x20 words, the SCU interrupts' SR (the upper half) and masks (the lower).
void setPriorities(const uint32_t* table)
{
	for (unsigned i = 0; i < 0x20; i++) {
		PRIORITIES[i] = table[i];
	}
}

// 0x300 and 0x304: the handler of SCU interrupt vector (0 for none).
void setScuHandler(uint32_t vector, uint32_t handler)
{
	REG32(HANDLERS + vector * 4) = handler ? handler : DEFAULT_RTS;
}

uint32_t getScuHandler(uint32_t vector)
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
void setVector(uint32_t vector, uint32_t handler)
{
	REG32(getVbr() + vector * 4) = handler ? handler : defaultVector(vector);
}

uint32_t getVector(uint32_t vector)
{
	return REG32(getVbr() + vector * 4);
}

// SF also clears when a command a game started without setting it ends, with ours still to run: then
// OREG31 (the last command run) isn't ours yet, so SF is set again for it.
void smpcCommand(uint8_t command)
{
	while (SMPC_SF & 1) {
	}
	SMPC_SF = 1;
	SMPC_COMREG = command;
	for (;;) {
		const uint32_t sr = getSr();
		setSr(sr | 0xF0);
		if (!(SMPC_SF & 1)) {
			if (SMPC_OREG(31) == command) {
				setSr(sr);
				return;
			}
			SMPC_SF = 1;
		}
		setSr(sr);
	}
}

// The console's area code, from the SMPC's status.
unsigned smpcArea(void)
{
	while (SMPC_SF & 1) {
	}
	SMPC_IREG(0) = 0x01;
	SMPC_IREG(1) = 0x00;
	SMPC_IREG(2) = 0xF0;
	smpcCommand(SMPC_INTBACK);
	return SMPC_OREG(9) & 0x0F;
}

// 0x320: r4 0 for 320 pixels across (26 MHz), else 352 (28 MHz). Back at line 56 of a picture once the
// SMPC has changed it, with the SCU set up again after its reset.
void changeClock(uint32_t mode)
{
	CLOCK_MODE = mode;
	SCU_AIACK = 0;
	SCU(0xB8) = 0;
	smpcCommand(SMPC_RESDISA);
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
	smpcCommand(SMPC_MSHON);
	smpcCommand(SMPC_RESENAB);
}

// 0x330: semaphore n taken, 1 when it was free.
uint32_t takeSemaphore(uint32_t n)
{
	uint32_t free;
	__asm__ volatile("tas.b @%1\n\tmovt %0" : "=r"(free) : "r"(SEMAPHORES + n) : "t", "memory");
	return free;
}

// 0x334
void clearSemaphore(uint32_t n)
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
void setScuMask(uint32_t mask)
{
	setMask(mask, mask);
}

// 0x344: the mask ANDed with r4, ORed with r5.
void changeScuMask(uint32_t and, uint32_t or)
{
	setMask((SCU_MASK & and) | or, (uint32_t) (int32_t) (int16_t) and);
}

// ---- The work RAM

// The table's functions through start.S, which keeps r2-r7 for them.
extern void setPrioritiesKept(void), setScuHandlerKept(void), getScuHandlerKept(void), setVectorKept(void),
	getVectorKept(void), changeClockKept(void), takeSemaphoreKept(void), clearSemaphoreKept(void),
	setScuMaskKept(void), changeScuMaskKept(void), bupInitKept(void), returnZero(void);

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
	// The clock change at the console's address too: games call 0x060006B0 without the table.
	REG32(WRAM_THROUGH + 0x6B0) = 0xD001402B;  // mov.l @(4, pc), r0; jmp @r0
	REG32(WRAM_THROUGH + 0x6B4) = 0x00090009;  // nop; nop
	REG32(WRAM_THROUGH + 0x6B8) = (uint32_t) changeClockKept;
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
	setFunction(0x26C, cdPlayerEntry);
	setFunction(0x274, doNothing);  // MPEG card check
	setFunction(0x280, setPrioritiesKept);
	setFunction(0x28C, returnZero);  // CD init's progress
	setFunction(0x29C, returnZero);  // CD init
	setFunction(0x2DC, doNothing);
	setFunction(0x300, setScuHandlerKept);
	setFunction(0x304, getScuHandlerKept);
	setFunction(0x310, setVectorKept);
	setFunction(0x314, getVectorKept);
	REG32(WRAM_THROUGH + 0x320) = 0x060006B0;
	setFunction(0x330, takeSemaphoreKept);
	setFunction(0x334, clearSemaphoreKept);
	setFunction(0x340, setScuMaskKept);
	setFunction(0x344, changeScuMaskKept);
	setFunction(0x358, bupInitKept);
	FREE_RAM = WRAM + 0xD00;
	REG32(WRAM + 0x348) = 0xFFFFFFFF;
	for (unsigned i = 0; i < 0x20; i++) {
		PRIORITIES[i] = prioritiesAtStart[i];
	}
	SLAVE_STACK = 0x06001000;
}

// The slave when the SMPC turns it on: started at the address the master left at 0x06000250.
uint32_t slaveMain(void)
{
	CCR = 0x11;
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
	// The console's slave reaches the game about 0x790 timer counts after its reset; some games race it.
	for (;;) {
		const unsigned high = FRCH;
		if (((high << 8) | FRCL) >= 0x790) {
			break;
		}
	}
	// A timer trigger from the master can come while the slave starts; a game finds the flags clear.
	(void) FTCSR;
	FTCSR = 0;
	return SLAVE_ENTRY;
}
