/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The low-level CD block: the CD block's own SH-1 firmware on the board in cdbl_*.c, in place of
 * cdb.c's high-level model. The SH-2 side sees the interface chip's host registers: the data port,
 * HIRQ and its mask, and CR1..CR4. The SH-1 catches up to the SH-2's time at each register access
 * and at its event. */
#include <stdio.h>
#include <stdlib.h>

#include "cdb_lle.h"
#include "cdbl.h"
#include "cdbl_disc.h"
#include "disc.h"
#include "parts.h"

bool CDBLLE_Active;

static uint8_t Rom[0x10000];
static struct Disc* Disc;
static uint16_t HirqMask, Command[4];
/* SH-1 cycles per SH-2 cycle, 32.32, and the fraction of a cycle carried. */
static uint64_t Ratio, Fraction;
static sscpu_timestamp_t LastTs;
/* The sector last read from the disc, with its subcode, and its frame address. */
static uint8_t Raw[2352 + 96];
static uint32_t RawAddress = ~0u;
/* An SH-2 event comes every so many SH-2 cycles, for the host interrupt's latency. */
enum { EVENT_PERIOD = 1024, SH1_HZ = 20000000 };

bool CDBLLE_Start(const uint8_t* rom)
{
	memcpy(Rom, rom, sizeof Rom);
	cdbl_init(Rom);
	if (!cdbl_ring_init(Rom))
		fprintf(stderr, "[CDB LLE] No disc authentication tables in this firmware\n");
	CDBLLE_Active = true;
	return true;
}

static void defaultTracks(void)
{
	/* One data track from 00:02:00 to the lead-out at 63:04:00, the latest the disc format allows. */
	cdbl_tracks.count = 1;
	cdbl_tracks.start[0] = 150;
	cdbl_tracks.control[0] = 0x41;
	cdbl_tracks.lead_out = 283800;
}

void CDBLLE_SetDisc(bool trayOpen, struct Disc* disc)
{
	Disc = trayOpen ? NULL : disc;
	RawAddress = ~0u;
	cdbl_drive_forget_subcode();
	if (Disc) {
		struct Toc toc;
		discToc(Disc, &toc);
		unsigned n = 0;
		for (unsigned t = toc.first_track; t <= toc.last_track && n < 99; t++) {
			if (!toc.tracks[t].valid)
				continue;
			cdbl_tracks.start[n] = 150 + toc.tracks[t].lba;
			cdbl_tracks.control[n] = (uint8_t)(toc.tracks[t].control << 4 | toc.tracks[t].adr);
			n++;
		}
		cdbl_tracks.count = n;
		cdbl_tracks.lead_out = 150 + toc.tracks[100].lba;
		if (!n)
			defaultTracks();
	} else {
		defaultTracks();
	}
	/* Before the board has run, the disc is just there. Otherwise the tray opens for a change and
	 * closes on the new disc, or stays open without one. */
	if (cdbl.chip.clock == 0 && !trayOpen) {
		cdbl_drive_set_disc(Disc != NULL);
		cdbl_reset();
		cdbl.lle_due = 0;
	} else if (trayOpen) {
		cdbl_drive_set_tray(true);
	} else {
		cdbl_drive_set_tray(true);
		cdbl_drive_set_disc(Disc != NULL);
		cdbl_drive_set_tray(false);
	}
}

struct Disc* CDBLLE_Disc(void)
{
	return Disc;
}

static bool readDisc(uint32_t frameAddress)
{
	if (!Disc || frameAddress < 150 || frameAddress >= cdbl_tracks.lead_out)
		return false;
	if (RawAddress != frameAddress) {
		discReadRaw(Disc, (int32_t)frameAddress - 150, Raw);
		RawAddress = frameAddress;
	}
	return true;
}

bool cdbl_disc_sector(uint32_t frameAddress, uint8_t* raw)
{
	if (!readDisc(frameAddress))
		return Disc && frameAddress >= cdbl_tracks.lead_out && cdbl_ring_sector(frameAddress, raw);
	memcpy(raw, Raw, 2352);
	return true;
}

bool cdbl_disc_subcode(uint32_t frameAddress, uint8_t* symbols)
{
	if (!readDisc(frameAddress))
		return false;
	memcpy(symbols, Raw + 2352, 96);
	return true;
}

void cdbl_disc_audio(const uint8_t* raw)
{
	CDB_BufferCDDA(raw);
}

void CDBLLE_SetClockRatio(uint32_t soundRatio)
{
	/* The sound ratio is 11.2896 MHz per SH-2 cycle, 32.32. */
	Ratio = (uint64_t)soundRatio * SH1_HZ / 11289600;
}

static void irqOut(void)
{
	SCU_SetInt(16, (cdbl_host_flags() & HirqMask) != 0);
}

sscpu_timestamp_t CDBLLE_Update(sscpu_timestamp_t timestamp)
{
	if (timestamp > LastTs) {
		Fraction += (uint64_t)(timestamp - LastTs) * Ratio;
		LastTs = timestamp;
		const uint64_t cycles = Fraction >> 32;
		Fraction &= 0xffffffffu;
		/* The board's clock may be ahead, after a host read that waited for the FIFO. */
		cdbl.lle_due += cycles;
		if (cdbl.lle_due > cdbl.chip.clock)
			cdbl_run_until(cdbl.lle_due);
		irqOut();
	}
	return timestamp + EVENT_PERIOD;
}

void CDBLLE_ResetTS(void)
{
	LastTs = 0;
}

void CDBLLE_Reset(bool poweringUp)
{
	if (poweringUp) {
		const bool present = Disc != NULL;
		cdbl_power();
		cdbl_drive_set_disc(present);
	} else {
		cdbl_reset();
	}
	cdbl.lle_due = cdbl.chip.clock;
	HirqMask = 0;
	memset(Command, 0, sizeof Command);
	irqOut();
}

uint16_t CDBLLE_Read(uint32_t offset)
{
	uint16_t value = 0;
	switch (offset) {
	case 0x0:
		/* A word the FIFO doesn't hold yet: the SH-1 runs on a little to put it there. */
		for (int i = 0; i < 64 && !cdbl_host_read(&value) && !cdbl.failed; i++)
			cdbl_run_until(cdbl.chip.clock + 64);
		break;
	case 0x2:
		value = cdbl_host_flags();
		break;
	case 0x3:
		value = HirqMask;
		break;
	case 0x6: case 0x7: case 0x8: case 0x9:
		value = cdbl_host_response_word(offset - 6);
		break;
	}
	return value;
}

void CDBLLE_Write(uint32_t offset, uint16_t db, uint16_t mask)
{
	switch (offset) {
	case 0x0:
		for (int i = 0; i < 64 && !cdbl_host_write(db & mask) && !cdbl.failed; i++)
			cdbl_run_until(cdbl.chip.clock + 64);
		break;
	case 0x2:
		cdbl_host_clear_flags(db | ~mask);
		break;
	case 0x3:
		HirqMask = (HirqMask & ~mask) | (db & mask);
		break;
	case 0x6: case 0x7: case 0x8: case 0x9:
		Command[offset - 6] = (Command[offset - 6] & ~mask) | (db & mask);
		if (offset == 0x9 && mask == 0xffff)
			cdbl_host_command(Command);
		break;
	}
	irqOut();
}

void CDBLLE_StateAction(struct StateMem* sm, bool load)
{
	if (!load)
		cdbl_chip_settle();
	STATE_VAR(sm, load, cdbl);
	STATE_VAR(sm, load, HirqMask);
	STATE_VAR(sm, load, Command);
	STATE_VAR(sm, load, Fraction);
	if (load) {
		RawAddress = ~0u;
		cdbl_loaded();
		irqOut();
	}
}
