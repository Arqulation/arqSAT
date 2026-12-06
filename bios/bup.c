/* Copyright (c) 2026 Magnominus
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The backup library: saves in the console's backup memory (device 0) and a backup cartridge's (1),
 * as arqSAT's src/bup.c reads and writes them. Backup memory is blocks (64 bytes inside, 512 on a
 * cartridge, 1024 on the 4 MiB one), its bytes on the odd addresses. The first block holds
 * "BackUpRam Format" over and over, the second nothing. A save's first block starts 80 00 00 00, then
 * its name (11 bytes), language, comment (10), date and size (big-endian); its other blocks start
 * 00 00 00 00. After those, from its first block on, come the numbers of its other blocks (16-bit, a 0
 * after the last), then its data.
 *
 * BUP_Init(lib, work, config) puts the functions' table at work (BUP_VECTOR); this code runs from the
 * ROM, so the 16 KiB library area holds its block lists instead. */
#include "kernel.h"

enum { BUP_NON = 1, BUP_UNFORMAT, BUP_WRITE_PROTECT, BUP_NOT_ENOUGH_MEMORY, BUP_NOT_FOUND, BUP_FOUND, BUP_NO_MATCH, BUP_BROKEN };
enum { HEAD = 0x22, MOST_BLOCKS = 4096 };

struct Device {
	volatile uint8_t* mem;  // byte i at mem[i * 2]
	uint32_t size, bs, total;
	uint16_t* list;
	uint8_t* used;
};

static uint32_t workArea(void)
{
	return BUP_VECTOR;
}

static bool device(uint32_t d, struct Device* dev)
{
	if (d == 0) {
		dev->mem = (volatile uint8_t*) 0x20180001;
		dev->size = 0x8000;
	} else if (d == 1 && REG8(0x24FFFFFF) >= 0x21 && REG8(0x24FFFFFF) <= 0x24) {
		dev->mem = (volatile uint8_t*) 0x24000001;
		dev->size = 0x80000u << (REG8(0x24FFFFFF) - 0x21);
	} else {
		return false;
	}
	dev->bs = dev->size <= 0x8000 ? 64 : dev->size >= 0x400000 ? 1024 : 512;
	dev->total = dev->size / dev->bs;
	dev->list = (uint16_t*) REG32(workArea() + 0x30);
	dev->used = (uint8_t*) dev->list + MOST_BLOCKS * 2;
	return true;
}

static uint8_t get(const struct Device* dev, uint32_t i)
{
	return dev->mem[i * 2];
}

static void put(const struct Device* dev, uint32_t i, uint8_t v)
{
	dev->mem[i * 2] = v;
}

static uint32_t get32(const struct Device* dev, uint32_t i)
{
	return (uint32_t) get(dev, i) << 24 | (uint32_t) get(dev, i + 1) << 16 | (uint32_t) get(dev, i + 2) << 8 | get(dev, i + 3);
}

static void put32(const struct Device* dev, uint32_t i, uint32_t v)
{
	put(dev, i, v >> 24);
	put(dev, i + 1, v >> 16);
	put(dev, i + 2, v >> 8);
	put(dev, i + 3, v);
}

static const char header[] = "BackUpRam Format";

static bool formatted(const struct Device* dev)
{
	for (unsigned i = 0; i < dev->bs; i++) {
		if (get(dev, i) != (uint8_t) header[i & 15]) {
			return false;
		}
	}
	return true;
}

// 0 when it's ready for a function, else why not.
static uint32_t ready(uint32_t d, struct Device* dev)
{
	if (!device(d, dev)) {
		return BUP_NON;
	}
	return formatted(dev) ? 0 : BUP_UNFORMAT;
}

static bool saveStarts(const struct Device* dev, uint32_t block)
{
	const uint32_t at = block * dev->bs;
	return (get(dev, at) & 0x80) && !get(dev, at + 1) && !get(dev, at + 2) && !get(dev, at + 3);
}

// The blocks of the save starting at first, in order, in dev->list: how many (0 if broken).
static unsigned blockList(const struct Device* dev, unsigned first)
{
	uint16_t* list = dev->list;
	unsigned n = 0, at = 1;
	list[n++] = first;
	uint32_t offset = first * dev->bs + HEAD;
	for (;;) {
		const unsigned next = (unsigned) get(dev, offset) << 8 | get(dev, offset + 1);
		if (!next) {
			return n;
		}
		if (next < 2 || next >= dev->total || n == MOST_BLOCKS) {
			return 0;
		}
		list[n++] = next;
		offset += 2;
		if (offset % dev->bs == 0) {
			if (at >= n) {
				return 0;
			}
			offset = list[at++] * dev->bs + 4;
		}
	}
}

// The first save from block `from` on whose name starts with name (up to 11; "" matches all), 0 for none.
static unsigned find(const struct Device* dev, const char* name, unsigned from)
{
	for (unsigned b = from < 2 ? 2 : from; b < dev->total; b++) {
		if (!saveStarts(dev, b)) {
			continue;
		}
		for (unsigned i = 0; i < 11; i++) {
			if (!name[i]) {
				return b;
			}
			if ((uint8_t) name[i] != get(dev, b * dev->bs + 0x04 + i)) {
				break;
			}
			if (i == 10) {
				return b;
			}
		}
	}
	return 0;
}

// The save at block's data to `to`, or compared with it (same): false if its block list is broken.
static bool readData(const struct Device* dev, unsigned block, uint8_t* to, bool verify, bool* same)
{
	const uint32_t size = get32(dev, block * dev->bs + 0x1E);
	const unsigned n = blockList(dev, block);
	if (!n || size >= dev->size) {
		return false;
	}
	// (Past the list of blocks, with its 0.)
	uint32_t skip = n * 2, got = 0;
	*same = true;
	for (unsigned i = 0; i < n && got < size; i++) {
		uint32_t inner = i ? 4 : HEAD, avail = dev->bs - inner;
		if (skip >= avail) {
			skip -= avail;
			continue;
		}
		inner += skip;
		avail -= skip;
		skip = 0;
		if (avail > size - got) {
			avail = size - got;
		}
		const uint32_t from = dev->list[i] * dev->bs + inner;
		for (uint32_t k = 0; k < avail; k++) {
			const uint8_t v = get(dev, from + k);
			if (!verify) {
				to[got + k] = v;
			} else if (to[got + k] != v) {
				*same = false;
				return true;
			}
		}
		got += avail;
	}
	return true;
}

static void markUsed(const struct Device* dev)
{
	memset(dev->used, 0, dev->total);
	dev->used[0] = dev->used[1] = 1;
	for (unsigned b = 2; b < dev->total; b++) {
		if (saveStarts(dev, b)) {
			const unsigned n = blockList(dev, b);
			for (unsigned i = 0; i < n; i++) {
				dev->used[dev->list[i]] = 1;
			}
		}
	}
}

static unsigned freeBlocks(const struct Device* dev)
{
	markUsed(dev);
	unsigned n = 0;
	for (unsigned b = 0; b < dev->total; b++) {
		n += !dev->used[b];
	}
	return n;
}

// The blocks a save of datasize bytes takes: the first holds bs - HEAD of the list and data, the others
// bs - 4; the list takes 2 a block.
static unsigned blocksFor(const struct Device* dev, uint32_t datasize)
{
	return (datasize + HEAD - 4 + dev->bs - 7) / (dev->bs - 6);
}

static void format(const struct Device* dev)
{
	for (uint32_t i = 0; i < dev->size; i++) {
		put(dev, i, i < dev->bs ? (uint8_t) header[i & 15] : 0);
	}
}

// The save described by the BupDir at dir, its data at data, in the free blocks (false: no room).
static bool add(const struct Device* dev, const uint8_t* dir, const uint8_t* data)
{
	const uint32_t size = be32(dir + 0x1C);
	markUsed(dev);
	const unsigned k = blocksFor(dev, size);
	unsigned n = 0;
	for (unsigned b = 2; b < dev->total && n < k; b++) {
		if (!dev->used[b]) {
			dev->list[n++] = b;
		}
	}
	if (n < k) {
		return false;
	}
	// The stream after the first block's head: the other blocks' numbers, a 0, then the data.
	const uint32_t length = k * 2 + size;
	uint32_t at = 0;
	for (unsigned i = 0; i < k; i++) {
		const uint32_t start = dev->list[i] * dev->bs;
		uint32_t inner = 4;
		for (uint32_t j = 0; j < 4; j++) {
			put(dev, start + j, 0);
		}
		if (!i) {
			put(dev, start, 0x80);
			for (unsigned j = 0; j < 11; j++) {
				put(dev, start + 0x04 + j, dir[j]);
			}
			put(dev, start + 0x0F, dir[0x17]);
			for (unsigned j = 0; j < 10; j++) {
				put(dev, start + 0x10 + j, dir[0x0C + j]);
			}
			put32(dev, start + 0x1A, be32(dir + 0x18));
			put32(dev, start + 0x1E, size);
			inner = HEAD;
		}
		for (; inner < dev->bs; inner++, at++) {
			uint8_t v = 0;
			if (at < length) {
				if (at < (k - 1) * 2) {
					const uint16_t next = dev->list[at / 2 + 1];
					v = at & 1 ? next : next >> 8;
				} else if (at >= k * 2) {
					v = data[at - k * 2];
				}
			}
			put(dev, start + inner, v);
		}
	}
	return true;
}

// ---- The functions

static uint32_t bupNothing(void)
{
	return 0;
}

static uint32_t bupSelPart(uint32_t d)
{
	struct Device dev;
	return device(d, &dev) ? 0 : BUP_NON;
}

static uint32_t bupFormat(uint32_t d)
{
	struct Device dev;
	if (!device(d, &dev)) {
		return BUP_NON;
	}
	format(&dev);
	return 0;
}

// The device's size, blocks, block size, free bytes, free blocks and how many saves of datasize fit.
static uint32_t bupStat(uint32_t d, uint32_t datasize, uint32_t* stat)
{
	struct Device dev;
	const uint32_t r = ready(d, &dev);
	if (r) {
		return r;
	}
	const unsigned room = freeBlocks(&dev);
	const int32_t bytes = (int32_t) ((dev.bs - 6) * room) - 30;
	stat[0] = dev.size;
	stat[1] = dev.total;
	stat[2] = dev.bs;
	stat[3] = bytes > 0 ? (uint32_t) bytes : 0;
	stat[4] = room;
	stat[5] = room / blocksFor(&dev, datasize);
	return 0;
}

static void name(const uint8_t* from, char* out)
{
	for (unsigned i = 0; i < 11; i++) {
		out[i] = (char) from[i];
	}
	out[11] = 0;
}

// dir: a BupDir (name 0x00, comment 0x0C, language 0x17, date 0x18, size 0x1C); keep nonzero: an
// existing save isn't written over.
static uint32_t bupWrite(uint32_t d, const uint8_t* dir, const uint8_t* data, uint32_t keep)
{
	struct Device dev;
	const uint32_t r = ready(d, &dev);
	if (r) {
		return r;
	}
	char n[12];
	name(dir, n);
	const unsigned old = find(&dev, n, 2);
	if (old && keep) {
		return BUP_FOUND;
	}
	unsigned room = freeBlocks(&dev);
	if (old) {
		room += blockList(&dev, old);
	}
	const uint32_t size = be32(dir + 0x1C);
	if (size >= dev.size || blocksFor(&dev, size) > room) {
		return BUP_NOT_ENOUGH_MEMORY;
	}
	if (old) {
		put(&dev, old * dev.bs, 0);
	}
	return add(&dev, dir, data) ? 0 : BUP_BROKEN;
}

static uint32_t readOrVerify(uint32_t d, const uint8_t* filename, uint8_t* data, bool verify)
{
	struct Device dev;
	const uint32_t r = ready(d, &dev);
	if (r) {
		return r;
	}
	char n[12];
	name(filename, n);
	const unsigned block = find(&dev, n, 2);
	if (!block) {
		return BUP_NOT_FOUND;
	}
	bool same;
	if (!readData(&dev, block, data, verify, &same)) {
		return BUP_BROKEN;
	}
	return same ? 0 : BUP_NO_MATCH;
}

static uint32_t bupRead(uint32_t d, const uint8_t* filename, uint8_t* data)
{
	return readOrVerify(d, filename, data, false);
}

static uint32_t bupVerify(uint32_t d, const uint8_t* filename, uint8_t* data)
{
	return readOrVerify(d, filename, data, true);
}

static uint32_t bupDelete(uint32_t d, const uint8_t* filename)
{
	struct Device dev;
	const uint32_t r = ready(d, &dev);
	if (r) {
		return r;
	}
	char n[12];
	name(filename, n);
	const unsigned block = find(&dev, n, 2);
	if (!block) {
		return BUP_NOT_FOUND;
	}
	put(&dev, block * dev.bs, 0);
	return 0;
}

// The saves whose names start with filename, as BupDirs at dir while count fit: how many (minus that
// when they don't fit).
static uint32_t bupDir(uint32_t d, const uint8_t* filename, uint32_t count, uint8_t* dir)
{
	struct Device dev;
	if (ready(d, &dev)) {
		return 0;
	}
	char n[12];
	name(filename, n);
	int32_t found = 0;
	for (unsigned b = find(&dev, n, 2); b; b = find(&dev, n, b + 1)) {
		found++;
	}
	if ((uint32_t) found > count) {
		return (uint32_t) -found;
	}
	for (unsigned b = find(&dev, n, 2); b; b = find(&dev, n, b + 1), dir += 0x24) {
		const uint32_t at = b * dev.bs;
		for (unsigned i = 0; i < 11; i++) {
			dir[i] = get(&dev, at + 0x04 + i);
		}
		dir[0x0B] = 0;
		for (unsigned i = 0; i < 10; i++) {
			dir[0x0C + i] = get(&dev, at + 0x10 + i);
		}
		dir[0x16] = 0;
		dir[0x17] = get(&dev, at + 0x0F);
		const uint32_t date = get32(&dev, at + 0x1A), size = get32(&dev, at + 0x1E);
		dir[0x18] = date >> 24;
		dir[0x19] = date >> 16;
		dir[0x1A] = date >> 8;
		dir[0x1B] = date;
		dir[0x1C] = size >> 24;
		dir[0x1D] = size >> 16;
		dir[0x1E] = size >> 8;
		dir[0x1F] = size;
		const unsigned blocks = blockList(&dev, b);
		const uint16_t shown = blocks ? blocks : blocksFor(&dev, size);
		dir[0x20] = shown >> 8;
		dir[0x21] = shown;
	}
	return found;
}

// Dates are minutes from 1980; a BupDate is year (from 1980), month, day, hour, minute, weekday.
static bool leap(unsigned y)
{
	return !(y % 4) && (y % 100 || !(y % 400));
}

static const uint16_t daysBefore[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };

static void bupGetDate(uint32_t minutes, uint8_t* date)
{
	uint32_t days = minutes / 1440;
	date[3] = minutes % 1440 / 60;
	date[4] = minutes % 60;
	date[5] = (days + 2) % 7;
	unsigned y = 1980;
	while (days >= (leap(y) ? 366u : 365u)) {
		days -= leap(y) ? 366 : 365;
		y++;
	}
	unsigned m = 11;
	while (daysBefore[m] + (uint32_t) (m >= 2 && leap(y)) > days) {
		m--;
	}
	date[0] = y - 1980;
	date[1] = m + 1;
	date[2] = days - daysBefore[m] - (m >= 2 && leap(y)) + 1;
}

static uint32_t bupSetDate(const uint8_t* date)
{
	const unsigned year = 1980 + date[0], month = date[1], day = date[2];
	uint32_t days = 0;
	for (unsigned y = 1980; y < year; y++) {
		days += leap(y) ? 366 : 365;
	}
	if (month >= 1 && month <= 12) {
		days += daysBefore[month - 1] + (month > 2 && leap(year));
	}
	days += day ? day - 1 : 0;
	return days * 1440 + date[3] * 60 + date[4];
}

// 0x358: the table at work, the devices in config (unit, partitions; inside, cartridge, none).
void bupInit(uint32_t lib, uint32_t work, uint32_t config)
{
	static const void* const table[12] = { bupNothing, bupSelPart, bupFormat, bupStat, bupWrite, bupRead,
	                                       bupDelete, bupDir, bupVerify, bupGetDate, bupSetDate, bupNothing };
	BUP_VECTOR = work;
	for (unsigned i = 0; i < 12; i++) {
		REG32(work + i * 4) = (uint32_t) table[i];
	}
	REG32(work + 0x30) = lib;
	struct Device dev;
	const bool cart = device(1, &dev);
	uint16_t* const c = (uint16_t*) config;
	c[0] = 1;
	c[1] = 1;
	c[2] = cart ? 2 : 0;
	c[3] = cart ? 1 : 0;
	c[4] = 0;
	c[5] = 0;
}
