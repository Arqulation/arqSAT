/* Copyright (c) 2026 Magnominus
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The open BIOS's registers, its RAM in the high work RAM and its parts. */
#ifndef KERNEL_H
#define KERNEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define REG8(a) (*(volatile uint8_t*) (a))
#define REG16(a) (*(volatile uint16_t*) (a))
#define REG32(a) (*(volatile uint32_t*) (a))

// The SH-2's own registers.
#define TIER REG8(0xFFFFFE10)
#define FTCSR REG8(0xFFFFFE11)
#define FRCH REG8(0xFFFFFE12)
#define FRCL REG8(0xFFFFFE13)
#define CCR REG8(0xFFFFFE92)
#define IPRB REG16(0xFFFFFE60)
#define VCRA REG16(0xFFFFFE62)
#define VCRB REG16(0xFFFFFE64)
#define VCRC REG16(0xFFFFFE66)
#define VCRD REG16(0xFFFFFE68)
#define ICR REG16(0xFFFFFEE0)
#define IPRA REG16(0xFFFFFEE2)
#define VCRWDT REG16(0xFFFFFEE4)
#define VCRDIV REG32(0xFFFFFF0C)
#define VCRDMA0 REG32(0xFFFFFFA0)
#define VCRDMA1 REG32(0xFFFFFFA8)
#define DVSR REG32(0xFFFFFF00)
#define DVDNTH REG32(0xFFFFFF10)
#define DVDNTL REG32(0xFFFFFF14)
#define BCR1 REG32(0xFFFFFFE0)
#define BCR2 REG32(0xFFFFFFE4)
#define WCR REG32(0xFFFFFFE8)
#define MCR REG32(0xFFFFFFEC)
#define RTCSR REG32(0xFFFFFFF0)
#define RTCOR REG32(0xFFFFFFF8)

// The SCU.
#define SCU(r) REG32(0x25FE0000 + (r))
#define SCU_IMS SCU(0xA0)
#define SCU_IST SCU(0xA4)
#define SCU_AIACK SCU(0xA8)

// The SMPC.
#define SMPC_IREG(n) REG8(0x20100001 + (n) * 2)
#define SMPC_COMREG REG8(0x2010001F)
#define SMPC_SR REG8(0x20100061)
#define SMPC_SF REG8(0x20100063)
#define SMPC_OREG(n) REG8(0x20100021 + (n) * 2)
#define SMPC_PDR1 REG8(0x20100075)
#define SMPC_PDR2 REG8(0x20100077)
#define SMPC_DDR1 REG8(0x20100079)
#define SMPC_DDR2 REG8(0x2010007B)
#define SMPC_IOSEL REG8(0x2010007D)
#define SMPC_EXLE REG8(0x2010007F)
enum { SMPC_MSHON = 0x00, SMPC_SSHON = 0x02, SMPC_SSHOFF = 0x03, SMPC_SNDON = 0x06, SMPC_SNDOFF = 0x07,
       SMPC_SYSRES = 0x0D, SMPC_CKCHG352 = 0x0E, SMPC_CKCHG320 = 0x0F, SMPC_INTBACK = 0x10, SMPC_SETTIME = 0x16,
       SMPC_SETSMEM = 0x17, SMPC_NMIREQ = 0x18, SMPC_RESENAB = 0x19, SMPC_RESDISA = 0x1A };

// VDP1, VDP2 and the sound chip, as the SH-2s see them.
#define VDP1_VRAM 0x25C00000
#define VDP1_FB 0x25C80000
#define VDP1_REG(r) REG16(0x25D00000 + (r))
#define VDP2_VRAM 0x25E00000
#define VDP2_CRAM 0x25F00000
#define VDP2_REG(r) REG16(0x25F80000 + (r))
#define SOUND_RAM 0x25A00000
#define SCSP_REG(r) REG16(0x25B00000 + (r))

// The high work RAM as the BIOS keeps it once a game runs (cache-through addresses for what both SH-2s
// share): 0x000 the master's vectors, 0x200 the function table, 0x400 the slave's vectors, 0x600 the
// default handlers, 0x900 + vector * 4 the SCU interrupts' handlers, 0xA80 their priorities, 0xB00 the
// semaphores, then the BIOS's own words; 0xD00 on is free for a disc's boot code.
#define WRAM 0x06000000
#define WRAM_THROUGH 0x26000000
#define FUNCTION(off) REG32(WRAM_THROUGH + (off))
#define SLAVE_ENTRY FUNCTION(0x250)
#define FREE_RAM FUNCTION(0x260)
#define SLAVE_SP FUNCTION(0x2AC)
#define AREA_FLAGS FUNCTION(0x248)
#define CLOCK_MODE REG32(WRAM + 0x324)
#define SCU_MASK REG32(WRAM + 0x348)
#define BUP_VECTOR REG32(WRAM + 0x354)
#define HANDLERS (WRAM + 0x900)
#define SEMAPHORES (WRAM_THROUGH + 0xB00)
#define DEFAULT_RTE (WRAM + 0x600)
#define DEFAULT_ERROR (WRAM + 0x604)
#define DEFAULT_RTS (WRAM + 0x610)

// By SCU interrupt (vector - 0x40), where a game finds them too: the SR its handler runs with in the
// upper half, the SCU interrupts it masks in the lower (function 0x280 changes them).
#define PRIORITIES ((volatile uint32_t*) (WRAM + 0xA80))
// The BIOS's own word: the slave's stack when 0x2AC holds none.
#define SLAVE_STACK REG32(WRAM_THROUGH + 0xBE0)

static inline uint32_t be32(const uint8_t* p)
{
	return (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3];
}

static inline uint32_t le32(const uint8_t* p)
{
	return (uint32_t) p[3] << 24 | (uint32_t) p[2] << 16 | (uint32_t) p[1] << 8 | p[0];
}

static inline void setSr(uint32_t sr)
{
	__asm__ volatile("ldc %0, sr" : : "r"(sr) : "memory");
}

static inline uint32_t getSr(void)
{
	uint32_t sr;
	__asm__ volatile("stc sr, %0" : "=r"(sr));
	return sr;
}

static inline uint32_t getVbr(void)
{
	uint32_t vbr;
	__asm__ volatile("stc vbr, %0" : "=r"(vbr));
	return vbr;
}

void* memcpy(void* to, const void* from, size_t n);
void* memset(void* to, int c, size_t n);
int memcmp(const void* a, const void* b, size_t n);

// start.S
extern const uint8_t interruptStubs[];
void enterGame(uint32_t pc, uint32_t sp);
void idle(void);

// kernel.c: the work RAM as a game finds it, the slave's start, and the functions games call.
void kernelInit(void);
uint32_t slaveMain(void);
void smpcCommand(uint8_t command);
unsigned smpcArea(void);
void changeClock(uint32_t mode);

// cd.c: the CD block. cdRead: sectors of 2048 bytes from fad on (false: the disc didn't give them).
enum { DISC_NONE, DISC_AUDIO, DISC_DATA, DISC_SATURN };
void cdInit(void);
void cdReset(void);
int cdAuthenticate(void);
bool cdRead(uint32_t fad, uint32_t count, void* to, uint32_t bytes);
void cdFinish(void);
// An audio CD: its table of contents (102 words), playing, and what the drive is doing.
enum { CD_BUSY, CD_PAUSE, CD_STANDBY, CD_PLAY, CD_SEEK, CD_SCAN, CD_OPEN, CD_NODISC };
bool cdToc(uint32_t* toc);
bool cdPlay(unsigned first, unsigned last);
bool cdPause(void);
bool cdResume(void);
bool cdStop(void);
unsigned cdStatus(unsigned* track, uint32_t* fad);

// start.S: the settings an emulator may change (bit 0 set: no intro).
extern const volatile uint32_t biosFlags;

// boot.c
void bootMain(void);
bool bootDisc(void);
void cdPlayer(void);

// start.S: cdPlayer on the boot stack, then the shell.
void cdPlayerEntry(void);

// intro.c
void intro(void);

// shell.c: the saves and the CD player, until there's a disc to boot.
void shell(void);

// bup.c: the backup library, and what its functions answer other than 0.
enum { BUP_NON = 1, BUP_UNFORMAT, BUP_WRITE_PROTECT, BUP_NOT_ENOUGH_MEMORY, BUP_NOT_FOUND, BUP_FOUND, BUP_NO_MATCH, BUP_BROKEN };
void bupInit(uint32_t lib, uint32_t work, uint32_t config);

#endif
