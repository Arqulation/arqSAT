/* Copyright (c) 2026 Magnominus
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * What's shown while there's no disc to start: the saves in the console's memory and a cartridge's
 * (looked through, copied across, deleted), and a CD's music. Text is 40 by 14 letters on NBG0, the
 * bar under the chosen row on NBG1. The saves go through the backup library's table as a game's do. */
#include "kernel.h"
#include "shell-font.h"

enum { COLS = 40, ROWS = 14, HEAD = 2, LIST = 4, SHOWN = 8, STATUS = 12, KEYS = 13 };
enum { MAP0 = 0x40000, MAP1 = 0x42000, BACK = 0x7FFFE, GLYPHS = 95, SOLID = 1 + GLYPHS * 2 };
enum { WHITE, DIM, BROWN, ON_BAR, BAR, PALETTES };
enum { PAPER = 0x16100C, INK = 0xF4ECE4, FAINT = 0x8A7A6E, TAN = 0xD8A070, BAR_COLOUR = 0x6E4E3A };  // (0xRRGGBB)
// The shell's memory, in the low work RAM, which booting a disc clears: the backup library's area and
// table, the saves' list, and a save being copied.
enum { LIB = 0x00220000, WORK = 0x00224000, DIRS = 0x00226000, MOST_SAVES = 512, DIR_SIZE = 0x24,
       BUFFER = 0x00240000, BUFFER_SIZE = 0x80000 };
enum { PAD_RIGHT = 0x8000, PAD_LEFT = 0x4000, PAD_DOWN = 0x2000, PAD_UP = 0x1000, PAD_START = 0x0800,
       PAD_A = 0x0400, PAD_C = 0x0200, PAD_B = 0x0100, PAD_R = 0x0080, PAD_X = 0x0040, PAD_Y = 0x0020,
       PAD_L = 0x0008 };
enum { SAVES, MUSIC };
enum { NO_QUESTION, ASK_DELETE, ASK_FORMAT };
enum { STOPPED, PLAYING, PAUSED };
enum { BUP_SELPART = 1, BUP_FORMAT, BUP_STAT, BUP_WRITE, BUP_READ, BUP_DELETE, BUP_DIR, BUP_VERIFY, BUP_GETDATE };

#define SLOT(n, r) SCSP_REG((n) * 0x20 + (r))

static struct {
	int tab;
	bool dirty;
	const char* message;
	int messageFrames;

	bool cart;
	int device, saves, sel, top, question;
	uint32_t state, total, room;

	int disc;
	bool known, swapped;
	int first, tracks, track, trackTop;
	int playing, grace, nowTrack;
	uint32_t nowAt;
	uint32_t toc[102];
} st;

static bool blank(void)
{
	return VDP2_REG(0x04) & 0x0008;
}

static void vblank(void)
{
	while (blank()) {
	}
	while (!blank()) {
	}
}

// ---- The screen

// The colour i fifteenths of the way from one to another, as VDP2 keeps it.
static uint16_t mix(uint32_t from, uint32_t to, unsigned i)
{
	unsigned out = 0;
	for (int shift = 16, at = 0; shift >= 0; shift -= 8, at += 5) {
		const unsigned a = from >> shift & 0xFF, b = to >> shift & 0xFF;
		out |= ((a * (15 - i) + b * i) / 15 >> 3) << at;
	}
	return (uint16_t) out;
}

static void screenStart(void)
{
	static const uint32_t inks[PALETTES][2] = {
		{ PAPER, INK }, { PAPER, FAINT }, { PAPER, TAN }, { BAR_COLOUR, INK }, { BAR_COLOUR, BAR_COLOUR },
	};
	volatile uint32_t* const cells = (volatile uint32_t*) VDP2_VRAM;
	for (int c = 0; c < GLYPHS; c++) {
		for (int y = 0; y < 16; y++) {
			cells[(1 + c * 2) * 8 + y] = shellFont[c][y];
		}
	}
	for (int y = 0; y < 8; y++) {
		cells[y] = 0;
		cells[SOLID * 8 + y] = 0x11111111;
	}
	memset((void*) (VDP2_VRAM + MAP0), 0, 0x4000);
	for (int p = 0; p < PALETTES; p++) {
		for (unsigned i = 1; i < 16; i++) {
			REG16(VDP2_CRAM + (p * 16 + i) * 2) = mix(inks[p][0], inks[p][1], i);
		}
	}
	REG16(VDP2_VRAM + BACK) = mix(PAPER, PAPER, 0);
	// Bank A the letters (NBG0 reads them at T1, NBG1 at T2), bank B the maps (T0, T1).
	VDP2_REG(0x10) = 0xE45E;
	VDP2_REG(0x12) = 0xEEEE;
	VDP2_REG(0x18) = 0x01EE;
	VDP2_REG(0x1A) = 0xEEEE;
	VDP2_REG(0x30) = 0x8000;
	VDP2_REG(0x32) = 0x8000;
	VDP2_REG(0x40) = MAP0 / 0x2000 * 0x0101;
	VDP2_REG(0x42) = MAP0 / 0x2000 * 0x0101;
	VDP2_REG(0x44) = MAP1 / 0x2000 * 0x0101;
	VDP2_REG(0x46) = MAP1 / 0x2000 * 0x0101;
	VDP2_REG(0x78) = 1;
	VDP2_REG(0x7C) = 1;
	VDP2_REG(0x88) = 1;
	VDP2_REG(0x8C) = 1;
	VDP2_REG(0xAC) = BACK >> 17;
	VDP2_REG(0xAE) = (BACK >> 1) & 0xFFFF;
	VDP2_REG(0xF8) = 0x0607;
	VDP2_REG(0x20) = 0x0003;
}

// VDP2 as the intro leaves it, for booting a disc.
static void screenEnd(void)
{
	VDP2_REG(0x20) = 0;
	for (int r = 0x0E; r < 0x100; r += 2) {
		VDP2_REG(r) = 0;
	}
	for (int i = 0; i < PALETTES * 16; i++) {
		REG16(VDP2_CRAM + i * 2) = 0;
	}
	memset((void*) VDP2_VRAM, 0, (SOLID + 1) * 32);
	memset((void*) (VDP2_VRAM + MAP0), 0, 0x4000);
	REG16(VDP2_VRAM + BACK) = 0;
}

static void put(int row, int col, int palette, char c)
{
	volatile uint16_t* const map = (volatile uint16_t*) (VDP2_VRAM + MAP0);
	const unsigned cell = 1 + (unsigned) ((c >= 32 && c < 127 ? c : '.') - 32) * 2;
	map[row * 128 + col] = (uint16_t) (palette << 12 | cell);
	map[row * 128 + 64 + col] = (uint16_t) (palette << 12 | (cell + 1));
}

static void text(int row, int col, int palette, const char* s)
{
	for (; *s && col < COLS; s++, col++) {
		put(row, col, palette, *s);
	}
}

// The bar under a row (-1: none).
static void bar(int row)
{
	volatile uint16_t* const map = (volatile uint16_t*) (VDP2_VRAM + MAP1);
	for (int r = 0; r < ROWS * 2; r++) {
		for (int c = 0; c < COLS; c++) {
			map[r * 64 + c] = r / 2 == row ? BAR << 12 | SOLID : 0;
		}
	}
}

// A row put together from pieces.
struct Line {
	char text[COLS];
	int n;
};

static void add(struct Line* l, const char* s)
{
	while (*s && l->n < COLS) {
		l->text[l->n++] = *s++;
	}
}

static void addBytes(struct Line* l, const uint8_t* s, int most)
{
	for (int i = 0; i < most && s[i] && l->n < COLS; i++) {
		l->text[l->n++] = (char) s[i];
	}
}

static void addNumber(struct Line* l, unsigned v, int width, char fill)
{
	char digits[10];
	int n = 0;
	do {
		digits[n++] = (char) ('0' + v % 10);
		v /= 10;
	} while (v);
	for (int i = n; i < width && l->n < COLS; i++) {
		l->text[l->n++] = fill;
	}
	while (n && l->n < COLS) {
		l->text[l->n++] = digits[--n];
	}
}

// Minutes and seconds from a count of CD frames.
static void addTime(struct Line* l, uint32_t frames)
{
	const unsigned seconds = frames / 75;
	addNumber(l, seconds / 60, 3, ' ');
	add(l, ":");
	addNumber(l, seconds % 60, 2, '0');
}

static void skipTo(struct Line* l, int col)
{
	while (l->n < col) {
		l->text[l->n++] = ' ';
	}
}

static void show(int row, int palette, const struct Line* l)
{
	for (int col = 0; col < COLS; col++) {
		put(row, col, palette, col < l->n ? l->text[col] : ' ');
	}
}

static void showRight(int row, int palette, const struct Line* l)
{
	for (int i = 0; i < l->n; i++) {
		put(row, COLS - 1 - l->n + i, palette, l->text[i]);
	}
}

static void say(const char* message)
{
	st.message = message;
	st.messageFrames = 180;
	st.dirty = true;
}

// ---- The pad

// The first pad's buttons held, from the SMPC (0 when it doesn't answer).
static unsigned pad(void)
{
	for (unsigned i = 0; SMPC_SF & 1; i++) {
		if (i == 400000) {
			return 0;
		}
	}
	SMPC_IREG(0) = 0x00;
	SMPC_IREG(1) = 0x08;
	SMPC_IREG(2) = 0xF0;
	SMPC_SF = 1;
	SMPC_COMREG = SMPC_INTBACK;
	for (unsigned i = 0; SMPC_SF & 1; i++) {
		if (i == 400000) {
			return 0;
		}
	}
	// By port: how many things are on it, then each one's kind and size and its data. Pads of every
	// kind start with the same two bytes of buttons, a 0 for one held.
	unsigned held = 0;
	for (unsigned port = 0, at = 0; port < 2 && !held; port++) {
		const unsigned count = SMPC_OREG(at++) & 0x0F;
		for (unsigned i = 0; i < count && at < 30; i++) {
			const unsigned id = SMPC_OREG(at++), size = id & 0x0F;
			if (!held && size >= 2 && id >> 4 <= 1) {
				held = (unsigned) (uint8_t) ~SMPC_OREG(at) << 8 | ((uint8_t) ~SMPC_OREG(at + 1) & 0xF8);
			}
			at += size;
		}
	}
	if (SMPC_SR & 0x20) {
		SMPC_IREG(0) = 0x40;
	}
	return held;
}

// ---- The saves

static uint32_t bup(unsigned function, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
	return ((uint32_t (*)(uint32_t, uint32_t, uint32_t, uint32_t)) REG32(BUP_VECTOR + function * 4))(a, b, c, d);
}

static const uint8_t* save(int i)
{
	return (const uint8_t*) (DIRS + i * DIR_SIZE);
}

static void loadSaves(void)
{
	uint32_t stat[6];
	st.state = bup(BUP_STAT, (uint32_t) st.device, 0, (uint32_t) stat, 0);
	st.total = st.state ? 0 : stat[1];
	st.room = st.state ? 0 : stat[4];
	st.saves = st.state ? 0 : (int) bup(BUP_DIR, (uint32_t) st.device, (uint32_t) "", MOST_SAVES, DIRS);
	if (st.sel >= st.saves) {
		st.sel = st.saves > 0 ? st.saves - 1 : 0;
	}
	st.dirty = true;
}

static void copySave(void)
{
	const uint8_t* const dir = save(st.sel);
	if (!st.cart) {
		say("There's no cartridge to copy to");
	} else if (be32(dir + 0x1C) > BUFFER_SIZE) {
		say("Too large to copy");
	} else if (bup(BUP_READ, (uint32_t) st.device, (uint32_t) dir, BUFFER, 0)) {
		say("It couldn't be read");
	} else {
		const uint32_t r = bup(BUP_WRITE, (uint32_t) st.device ^ 1, (uint32_t) dir, BUFFER, 1);
		say(!r ? (st.device ? "Copied to the console" : "Copied to the cartridge")
		    : r == BUP_FOUND ? "It's already there"
		    : r == BUP_NOT_ENOUGH_MEMORY ? "There's no room for it there"
		    : r == BUP_UNFORMAT ? "The other memory isn't formatted" : "It couldn't be copied");
	}
}

static void savesKeys(unsigned pressed)
{
	if (st.question) {
		if (pressed & PAD_A) {
			if (st.question == ASK_DELETE) {
				bup(BUP_DELETE, (uint32_t) st.device, (uint32_t) save(st.sel), 0, 0);
				say("Deleted");
			} else {
				bup(BUP_FORMAT, (uint32_t) st.device, 0, 0, 0);
				say("Formatted");
			}
			loadSaves();
		}
		if (pressed & (PAD_A | PAD_B)) {
			st.question = NO_QUESTION;
			st.dirty = true;
		}
		return;
	}
	if (pressed & PAD_UP && st.sel > 0) {
		st.sel--;
		st.dirty = true;
	}
	if (pressed & PAD_DOWN && st.sel + 1 < st.saves) {
		st.sel++;
		st.dirty = true;
	}
	if (pressed & (PAD_LEFT | PAD_RIGHT) && st.cart) {
		st.device ^= 1;
		st.sel = 0;
		loadSaves();
	}
	if (pressed & PAD_A && st.saves > 0) {
		copySave();
	}
	if (pressed & PAD_X && st.saves > 0) {
		st.question = ASK_DELETE;
		st.dirty = true;
	}
	if (pressed & PAD_Y && st.state != BUP_NON) {
		st.question = ASK_FORMAT;
		st.dirty = true;
	}
}

static void savesDraw(void)
{
	struct Line l;
	text(HEAD, 1, st.device ? DIM : WHITE, "Console");
	if (st.cart) {
		text(HEAD, 10, st.device ? WHITE : DIM, "Cartridge");
	}
	if (!st.state) {
		l.n = 0;
		addNumber(&l, st.room, 0, ' ');
		add(&l, " of ");
		addNumber(&l, st.total, 0, ' ');
		add(&l, " free");
		showRight(HEAD, DIM, &l);
	}
	text(HEAD + 1, 1, BROWN, "Name");
	text(HEAD + 1, 13, BROWN, "Comment");
	text(HEAD + 1, 24, BROWN, "Date");
	text(HEAD + 1, 35, BROWN, "Size");
	if (st.sel < st.top) {
		st.top = st.sel;
	} else if (st.sel >= st.top + SHOWN) {
		st.top = st.sel - SHOWN + 1;
	}
	if (st.state == BUP_UNFORMAT) {
		text(LIST, 1, DIM, "Not formatted");
	} else if (st.saves < 0) {
		text(LIST, 1, DIM, "Too many saves to list");
	} else if (!st.saves) {
		text(LIST, 1, DIM, "No saves");
	}
	for (int i = 0; i < SHOWN && st.top + i < st.saves; i++) {
		const uint8_t* const dir = save(st.top + i);
		uint8_t date[6];
		bup(BUP_GETDATE, be32(dir + 0x18), (uint32_t) date, 0, 0);
		l.n = 0;
		skipTo(&l, 1);
		addBytes(&l, dir, 11);
		skipTo(&l, 13);
		addBytes(&l, dir + 0x0C, 10);
		skipTo(&l, 24);
		addNumber(&l, 1980 + date[0], 4, '0');
		add(&l, "-");
		addNumber(&l, date[1], 2, '0');
		add(&l, "-");
		addNumber(&l, date[2], 2, '0');
		skipTo(&l, 35);
		addNumber(&l, (unsigned) dir[0x20] << 8 | dir[0x21], 4, ' ');
		show(LIST + i, st.top + i == st.sel ? ON_BAR : WHITE, &l);
	}
	bar(st.saves > 0 ? LIST + st.sel - st.top : -1);
	if (st.saves > SHOWN) {
		l.n = 0;
		addNumber(&l, (unsigned) st.sel + 1, 0, ' ');
		add(&l, " of ");
		addNumber(&l, (unsigned) st.saves, 0, ' ');
		showRight(STATUS, DIM, &l);
	}
	if (st.question) {
		text(STATUS, 1, WHITE, st.question == ASK_DELETE ? "Delete this save?" : "Erase every save here?");
		text(KEYS, 1, DIM, "A yes  B no");
	} else {
		text(KEYS, 1, DIM, st.cart ? "A copy  X delete  Y format" : "X delete  Y format");
	}
}

// ---- The disc

static uint32_t trackStart(int track)
{
	return st.toc[track - 1] & 0xFFFFFF;
}

static uint32_t trackEnd(int track)
{
	return track < st.first + st.tracks - 1 ? trackStart(track + 1) : st.toc[101] & 0xFFFFFF;
}

static bool isData(int track)
{
	return st.toc[track - 1] & 0x40000000;
}

static void noDisc(void)
{
	st.disc = DISC_NONE;
	st.tracks = st.track = st.trackTop = 0;
	st.playing = STOPPED;
	st.dirty = true;
}

// The disc in the drive looked at, once it's there (true: a game's, put in while the shell was up).
static bool discCheck(void)
{
	unsigned track;
	uint32_t at;
	const unsigned drive = cdStatus(&track, &at);
	if (drive == CD_OPEN || drive == CD_NODISC) {
		if (st.disc != DISC_NONE || !st.swapped) {
			noDisc();
		}
		st.known = st.swapped = true;
		return false;
	}
	if (drive == CD_BUSY) {
		return false;
	}
	if (!st.known || (st.swapped && st.disc == DISC_NONE)) {
		const bool swapped = st.swapped;
		noDisc();
		st.disc = cdAuthenticate();
		st.known = true;
		st.swapped = false;
		if (st.disc == DISC_SATURN && swapped) {
			return true;
		}
		if (st.disc != DISC_NONE && cdToc(st.toc)) {
			st.first = st.toc[99] >> 16 & 0xFF;
			st.tracks = (int) (st.toc[100] >> 16 & 0xFF) - st.first + 1;
			if (st.first < 1 || st.tracks < 0 || st.first + st.tracks > 100) {
				st.tracks = 0;
			}
		}
		return false;
	}
	if (st.playing != STOPPED) {
		if (st.grace) {
			st.grace--;
		} else if (st.playing == PLAYING && drive != CD_PLAY && drive != CD_SEEK) {
			st.playing = STOPPED;
		}
		st.nowTrack = (int) track;
		st.nowAt = at;
		st.dirty = true;
	}
	return false;
}

static void musicKeys(unsigned pressed)
{
	if (pressed & PAD_UP && st.track > 0) {
		st.track--;
		st.dirty = true;
	}
	if (pressed & PAD_DOWN && st.track + 1 < st.tracks) {
		st.track++;
		st.dirty = true;
	}
	if (pressed & PAD_A && st.tracks) {
		const int track = st.first + st.track;
		if (isData(track)) {
			say("That track isn't music");
		} else if (cdPlay((unsigned) track, (unsigned) (st.first + st.tracks - 1))) {
			st.playing = PLAYING;
			st.grace = 6;
			st.nowTrack = track;
			st.nowAt = trackStart(track);
			st.dirty = true;
		}
	}
	if (pressed & PAD_B && st.playing != STOPPED) {
		cdStop();
		st.playing = STOPPED;
		st.dirty = true;
	}
	if (pressed & PAD_C && st.playing != STOPPED) {
		if (st.playing == PLAYING ? cdPause() : cdResume()) {
			st.playing = st.playing == PLAYING ? PAUSED : PLAYING;
			st.grace = 6;
			st.dirty = true;
		}
	}
}

static void musicDraw(void)
{
	static const char* const kinds[] = { "No disc", "Music CD", "Data disc", "Game disc" };
	struct Line l;
	text(HEAD, 1, WHITE, st.known ? kinds[st.disc] : "Looking at the disc");
	if (st.tracks) {
		l.n = 0;
		addNumber(&l, (unsigned) st.tracks, 0, ' ');
		add(&l, st.tracks == 1 ? " track" : " tracks");
		addTime(&l, (st.toc[101] & 0xFFFFFF) - trackStart(st.first));
		showRight(HEAD, DIM, &l);
	}
	if (st.track < st.trackTop) {
		st.trackTop = st.track;
	} else if (st.track >= st.trackTop + SHOWN) {
		st.trackTop = st.track - SHOWN + 1;
	}
	for (int i = 0; i < SHOWN && st.trackTop + i < st.tracks; i++) {
		const int track = st.first + st.trackTop + i;
		l.n = 0;
		skipTo(&l, 1);
		add(&l, st.playing != STOPPED && track == st.nowTrack ? "> " : "  ");
		add(&l, "Track ");
		addNumber(&l, (unsigned) track, 2, '0');
		skipTo(&l, 16);
		if (isData(track)) {
			add(&l, "  data");
		} else {
			addTime(&l, trackEnd(track) - trackStart(track));
		}
		show(LIST + i, st.trackTop + i == st.track ? ON_BAR : isData(track) ? DIM : WHITE, &l);
	}
	bar(st.tracks ? LIST + st.track - st.trackTop : -1);
	if (st.tracks > SHOWN) {
		l.n = 0;
		addNumber(&l, (unsigned) st.track + 1, 0, ' ');
		add(&l, " of ");
		addNumber(&l, (unsigned) st.tracks, 0, ' ');
		showRight(STATUS, DIM, &l);
	}
	if (st.playing != STOPPED && !st.message) {
		l.n = 0;
		skipTo(&l, 1);
		add(&l, st.playing == PLAYING ? "Playing track " : "Paused at track ");
		addNumber(&l, (unsigned) st.nowTrack, 2, '0');
		const uint32_t from = st.nowTrack >= st.first && st.nowTrack < st.first + st.tracks ? trackStart(st.nowTrack) : st.nowAt;
		addTime(&l, st.nowAt > from ? st.nowAt - from : 0);
		show(STATUS, WHITE, &l);
	}
	text(KEYS, 1, DIM, "A play  B stop  C pause");
}

// ---- All of it

static void draw(void)
{
	struct Line empty = { .n = 0 };
	for (int row = 0; row < ROWS; row++) {
		show(row, WHITE, &empty);
	}
	text(0, 1, BROWN, "arqSAT");
	text(0, 26, st.tab == SAVES ? WHITE : DIM, "Saves");
	text(0, 34, st.tab == MUSIC ? WHITE : DIM, "Music");
	if (st.question) {
	} else if (st.message) {
		text(STATUS, 1, BROWN, st.message);
	} else if (st.disc == DISC_SATURN) {
		text(STATUS, 1, BROWN, "Start plays the game disc");
	}
	if (st.tab == SAVES) {
		savesDraw();
	} else {
		musicDraw();
	}
	text(KEYS, 31, DIM, "L R page");
	st.dirty = false;
}

void shell(void)
{
	uint16_t config[6];
	memset(&st, 0, sizeof st);
	bupInit(LIB, WORK, (uint32_t) config);
	st.cart = config[3] != 0;
	// A CD's sound, straight through to both speakers.
	SLOT(16, 0x16) = 7 << 5 | 0x1F;
	SLOT(17, 0x16) = 7 << 5 | 0x0F;
	SCSP_REG(0x400) = 0x000F;
	screenStart();
	loadSaves();
	discCheck();
	if (st.disc == DISC_AUDIO || st.disc == DISC_DATA) {
		st.tab = MUSIC;
	}
	draw();

	unsigned before = 0xFFFF, repeat = 0;
	for (unsigned frame = 0;; frame++) {
		vblank();
		const unsigned held = pad();
		unsigned pressed = held & ~before;
		// Up and down go on while they're held.
		repeat = held & before & (PAD_UP | PAD_DOWN) ? repeat + 1 : 0;
		if (repeat >= 24 && !(repeat & 3)) {
			pressed |= held & (PAD_UP | PAD_DOWN);
		}
		before = held;
		if (pressed & (PAD_L | PAD_R) && !st.question) {
			st.tab ^= 1;
			st.dirty = true;
		}
		if (pressed & PAD_START) {
			if (st.disc == DISC_SATURN) {
				break;
			}
			say(st.disc == DISC_NONE ? "There's no disc" : "This disc isn't a game");
		}
		if (st.tab == SAVES) {
			savesKeys(pressed);
		} else {
			musicKeys(pressed);
		}
		if (frame % 10 == 0 && discCheck()) {
			break;
		}
		if (st.messageFrames && !--st.messageFrames) {
			st.message = NULL;
			st.dirty = true;
		}
		if (st.dirty) {
			draw();
		}
	}

	if (st.playing != STOPPED) {
		cdPause();
	}
	SLOT(16, 0x16) = 0;
	SLOT(17, 0x16) = 0;
	SCSP_REG(0x400) = 0;
	screenEnd();
}
