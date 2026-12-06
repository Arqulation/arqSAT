/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The low-level CD block's SH-1 board: its memory map and bus timing, the interface chip, the drive
 * link and the disc drive on it. A C port of LysergicWarp's CD block emulator
 * (https://github.com/LysergicWarp/Sega-Saturn-CDB-Emulator, commit 303de90), src/board/board.cpp,
 * src/board/interface.cpp, src/board/link.cpp and src/drive/disc.cpp:
 *
 *   Copyright (c) 2026, LysergicWarp. BSD 3-Clause License; see cdbl_sh1.c for its terms.
 *
 * The board has no MPEG card here, and the original's checks, log, stops and caller-fed drives are
 * left out. Its notes on what is unconfirmed on hardware are kept where the code makes the choice.
 * Section and table numbers are the SH7032/SH7034 Hardware Manual's (REJ09B0272-0700). */
#include <stdio.h>

#include "cdbl.h"
#include "cdbl_disc.h"

Cdbl cdbl;
static const uint8_t* Rom;

/* The board's memories but the ROM: the 512 KB buffer with two bytes past it that the firmware's
 * startup probe of the buffer touches, the on-chip RAM and the interface chip's registers. */
enum { ROM_SIZE = 0x10000, BUFFER_SIZE = 0x80000, PROBE_SIZE = 2, RAM_SIZE = 0x1000, INTERFACE_SIZE = 0x20 };
/* The MPEG card's register windows and ROM, empty on this board. */
enum { CARD_WINDOW_A = 0x100000, CARD_WINDOW_B = 0x180000, CARD_WINDOW_SIZE = 0x100 };

enum { T_ROM, T_BUFFER, T_PROBE, T_INTERFACE, T_CARD, T_MODULES, T_CARD_ROM, T_RAM, T_UNMAPPED };
typedef struct { int device; uint32_t offset; } Target;

static void fail(const char* text, uint32_t address) {
    if (!cdbl.failed)
        fprintf(stderr, "[CDB LLE] %s at 0x%08x (PC 0x%08x); the CD block stops\n", text, (unsigned)address,
                (unsigned)cdbl.cpu.pc);
    cdbl.failed = true;
}

/* Where an access goes, by the address decode of section 8.3: A31..A28 are ignored, A27 selects the
 * 8- or 16-bit half of an area and A26..A24 the area. */
static inline Target decode(uint32_t address, unsigned size) {
    const uint32_t a = address & 0x0fffffff, o = a & 0x00ffffff;
    const bool wide = (a & 0x08000000) != 0;
    switch (a >> 24 & 7) {
    case 0: /* the mask ROM, repeating through area 0 */
        return (Target){T_ROM, a & (ROM_SIZE - 1)};
    case 1:
        if (!wide)
            break;
        if (o < BUFFER_SIZE)
            return (Target){T_BUFFER, o};
        if (o + size <= BUFFER_SIZE + PROBE_SIZE)
            return (Target){T_PROBE, o - BUFFER_SIZE};
        break;
    case 2:
        if (!wide)
            break;
        if (o < INTERFACE_SIZE)
            return (Target){T_INTERFACE, o};
        if ((o >= CARD_WINDOW_A && o < CARD_WINDOW_A + CARD_WINDOW_SIZE) ||
            (o >= CARD_WINDOW_B && o < CARD_WINDOW_B + CARD_WINDOW_SIZE))
            return (Target){T_CARD, o};
        break;
    case 5: /* the on-chip modules, repeating through the 8-bit half */
        if (!wide)
            return (Target){T_MODULES, a & (CDBL_MODULE_SPACE - 1)};
        break;
    case 6: /* CS6: the card ROM */
        if (wide)
            return (Target){T_CARD_ROM, o};
        break;
    case 7: /* the on-chip RAM, repeating through the 16-bit half */
        if (wide)
            return (Target){T_RAM, o & (RAM_SIZE - 1)};
        break;
    }
    return (Target){T_UNMAPPED, 0};
}

/* Whether code there is fetched 32 bits at a time: the on-chip ROM and RAM. */
static inline bool wide_fetch(const Target* t) { return t->device == T_ROM || t->device == T_RAM; }

/* The states of a CPU access as the bus state controller's registers set them (Table 8.4 and
 * section 8.5). The on-chip ROM and RAM take one state and are 32 bits wide. Every other device is
 * on a 16-bit bus, where a longword is two cycles, but the modules below MODULE_16_BIT, a cycle a
 * byte. */
static unsigned bus_states(const Target* t, uint32_t address, unsigned size, bool write) {
    const unsigned cycles = size == 4 ? 2 : 1;
    if (t->device == T_BUFFER || t->device == T_PROBE) {
        unsigned states = 0;
        for (unsigned i = 0; i < cycles; ++i)
            states += cdbl_chip_area1_states((address & 0x0fffffff) + 2 * i, write);
        return states;
    }
    cdbl_chip_left_area1();
    switch (t->device) {
    case T_ROM: case T_RAM: return 1;
    case T_MODULES: return CDBL_MODULE_STATES * (t->offset < CDBL_MODULE_16_BIT ? size : cycles);
    case T_INTERFACE: case T_CARD: return cycles * cdbl_chip_long_wait_states(false);
    case T_CARD_ROM: return cycles * cdbl_chip_long_wait_states(true);
    default: return 0;
    }
}

/* The entry of an interrupt or an address error takes five states, a fetch from the code it leaves
 * and its three accesses (Table 5.5, Programming Manual Figures 7.93 and 7.95). An entry that ends
 * SLEEP takes three states more. An illegal instruction's entry takes TRAPA's time at its address. */
enum { ENTRY_STATES = 5, WAKE_STATES = 3, TRAPA_OPCODE = 0xc300 };

static inline uint32_t big(const uint8_t* p, unsigned size) {
    uint32_t value = 0;
    for (unsigned i = 0; i < size; ++i)
        value = value << 8 | p[i];
    return value;
}

static inline void put(uint8_t* p, unsigned size, uint32_t value) {
    for (unsigned i = 0; i < size; ++i)
        p[i] = (uint8_t)(value >> (8 * (size - 1 - i)));
}

/* What a read from the card's absent bus gives: all ones, as a bus floating high would. */
static inline uint32_t floating(unsigned size) { return size == 4 ? 0xffffffff : size == 2 ? 0xffff : 0xff; }

/* The cycles pass, with the devices' events at their times. Most instructions pass no device event. */
static void advance_events(uint64_t elapsed);
static inline void advance(uint64_t elapsed) {
    if (cdbl.chip.clock + elapsed < cdbl.device_due) {
        if (elapsed)
            cdbl_chip_advance(elapsed);
        return;
    }
    advance_events(elapsed);
}

/* The interface chip (YGR019A, or the interface half of YGR022) as the SH-1 sees it: word registers
 * from 0x0a000000. Its host side holds CR1..CR4, the host's interrupt flags and the transfer FIFO;
 * its drive side takes the sector header and subcode sync flags that raise IRQ7, the sector bytes it
 * hands to DMA channel 0, the decoder status and the subcode symbol. The FIFO keeps its words by
 * position, as Ymir and Yabause model it, because the firmware's startup test of the interface reads
 * its words back after emptying it. */
#define I cdbl.iface
enum { DATA = 0x00, TRANSFER = 0x02, IRQ6_FLAGS = 0x04, IRQ7_FLAGS = 0x06, IRQ6_ENABLES = 0x08, IRQ7_ENABLES = 0x0a,
       CR1 = 0x10, CR4 = 0x16, SUBCODE = 0x18, DECODER_STATUS = 0x1c, HIRQ = 0x1e };
/* The transfer control: words from the host, the FIFO's reset and the transfer enable, whose bit
 * reads set while the FIFO is empty. IRQ6's flags: the host wrote CR4, and it read CR4. */
enum { FROM_HOST = 0x0001, FIFO_RESET = 0x0002, TRANSFER_ENABLE = 0x0004, FIFO_EMPTY = 0x0004, CR4_WRITTEN = 0x0001,
       RESPONSE_READ = 0x0002 };
enum { HEADER_SYNC = 0x0010, SUBCODE_SYNC = 0x0020, SUBCODE_BLOCK = 0x0040 };
#define REG(offset) I.regs[(offset) / 2]

static void iface_lines(void) {
    /* Each line is asserted while a flag is set with its enable. */
    cdbl_chip_set_irq(6, (REG(IRQ6_FLAGS) & REG(IRQ6_ENABLES)) != 0);
    cdbl_chip_set_irq(7, (REG(IRQ7_FLAGS) & REG(IRQ7_ENABLES)) != 0);
}

static void iface_put(uint16_t word) {
    if (I.port_count < CDBL_PORT_WORDS) {
        I.port[(I.port_head + I.port_count) % CDBL_PORT_WORDS] = word;
        ++I.port_count;
    }
    I.storage[I.write_at] = word;
    I.write_at = (I.write_at + 1) % CDBL_FIFO_WORDS;
}

static uint16_t iface_take(void) {
    /* The empty FIFO gives the stored word at the read position. */
    uint16_t word = I.storage[I.read_at];
    if (I.port_count) {
        word = I.port[I.port_head];
        I.port_head = (I.port_head + 1) % CDBL_PORT_WORDS;
        --I.port_count;
    }
    I.read_at = (I.read_at + 1) % CDBL_FIFO_WORDS;
    return word;
}

static void iface_reset(void) {
    memset(&I, 0, sizeof I);
    iface_lines();
}

static uint16_t iface_peek(unsigned offset) {
    switch (offset) {
    case DATA: return I.port_count ? I.port[I.port_head] : I.storage[I.read_at];
    case TRANSFER: return (uint16_t)((REG(TRANSFER) & ~FIFO_EMPTY) | (I.port_count ? 0 : FIFO_EMPTY));
    case CR1: case CR1 + 2: case CR1 + 4: case CR4: return I.command[(offset - CR1) / 2];
    case HIRQ: return I.hirq;
    }
    return REG(offset);
}

/* DREQ1: channel 1 moves words while the FIFO allows. In single address mode the chip hands the word
 * over with DACK. In dual address mode the channel's own access of the data port moves it, which the
 * size of the FIFO shows. */
void cdbl_iface_service(void) {
    if (I.servicing)
        return;
    I.servicing = true;
    while (REG(TRANSFER) & TRANSFER_ENABLE) {
        const unsigned before = I.port_count;
        uint16_t word = 0;
        if (REG(TRANSFER) & FROM_HOST) {
            if (!I.port_count)
                break;
            word = I.port[I.port_head];
            if (!cdbl_chip_dreq(1, &word))
                break;
            if (I.port_count == before)
                iface_take();
        } else {
            if (I.port_count >= CDBL_FIFO_WORDS)
                break;
            if (!cdbl_chip_dreq(1, &word))
                break;
            if (I.port_count == before)
                iface_put(word);
        }
    }
    I.servicing = false;
}

static uint16_t iface_read(unsigned offset) {
    if (offset == DATA) {
        const uint16_t word = iface_take();
        cdbl_iface_service();
        return word;
    }
    return iface_peek(offset);
}

static void iface_write(unsigned offset, uint16_t value, uint16_t lanes) {
#define MERGE(old) (uint16_t)(((old) & ~lanes) | (value & lanes))
    switch (offset) {
    case DATA:
        /* Data written toward the host. */
        if (I.port_count < CDBL_FIFO_WORDS)
            iface_put(value & lanes);
        return;
    case TRANSFER:
        REG(TRANSFER) = MERGE(REG(TRANSFER));
        if (value & lanes & FIFO_RESET) {
            /* Both positions back to the start, the stored words kept. */
            I.port_count = I.port_head = 0;
            I.read_at = I.write_at = 0;
        }
        cdbl_iface_service();
        return;
    case IRQ6_FLAGS: case IRQ7_FLAGS:
        /* A write clears the flags written as 0. */
        REG(offset) &= (uint16_t)(value | ~lanes);
        iface_lines();
        return;
    case IRQ6_ENABLES: case IRQ7_ENABLES:
        REG(offset) = MERGE(REG(offset));
        iface_lines();
        return;
    case CR1: case CR1 + 2: case CR1 + 4: case CR4:
        I.response[(offset - CR1) / 2] = MERGE(I.response[(offset - CR1) / 2]);
        return;
    case HIRQ:
        /* The SH-1 sets the host's interrupt flags. The host clears them. */
        I.hirq |= value & lanes;
        return;
    }
    REG(offset) = MERGE(REG(offset));
#undef MERGE
}

static void iface_decoder_flags(uint16_t bits) {
    REG(IRQ7_FLAGS) |= bits;
    iface_lines();
}

/* Sector words on DREQ0 until the loaded bytes or channel 0's count run out. */
static void iface_decoder_transfer(void) {
    while (I.sector_size - I.sector_taken >= 2) {
        uint16_t word = (uint16_t)(I.sector[I.sector_taken] << 8 | I.sector[I.sector_taken + 1]);
        if (!cdbl_chip_dreq(0, &word))
            break;
        I.sector_taken += 2;
    }
}

/* The host side, for cdb_lle.c. */
void cdbl_host_command(const uint16_t cr[4]) {
    memcpy(I.command, cr, sizeof I.command);
    REG(IRQ6_FLAGS) |= CR4_WRITTEN;
    iface_lines();
}

/* One response word, 0 for CR1 to 3 for CR4. Reading CR4 marks the response read. */
uint16_t cdbl_host_response_word(unsigned index) {
    if (index == 3) {
        REG(IRQ6_FLAGS) |= RESPONSE_READ;
        iface_lines();
    }
    return I.response[index];
}

uint16_t cdbl_host_flags(void) { return I.hirq; }
void cdbl_host_clear_flags(uint16_t keep) { I.hirq &= keep; }

bool cdbl_host_write(uint16_t word) {
    cdbl_iface_service();
    if (I.port_count >= CDBL_FIFO_WORDS)
        return false;
    iface_put(word);
    cdbl_iface_service();
    return true;
}

bool cdbl_host_read(uint16_t* word) {
    cdbl_iface_service();
    if (!I.port_count)
        return false;
    *word = iface_take();
    cdbl_iface_service();
    return true;
}
#undef REG
#undef I

/* The drive link: SCI0 in clocked synchronous mode, the drive's byte strobe COMREQ on TIOCB3 and its
 * link frame start COMSYNC on PB2. A link frame is the drive's strobes, 13 for a whole one with
 * COMSYNC low on the first. A transfer ends after its 8 bit times, and one still running when the
 * drive moves on loses both bytes. A strobe the SH-1 does not answer starts no transfer. */
#define L cdbl.link

static void link_start(const uint8_t* bytes) {
    for (unsigned i = 0; i < CDBL_LINK_FRAME; ++i) {
        L.strobes[i].comsync = i != 0;
        L.strobes[i].byte = bytes[i];
    }
    L.count = CDBL_LINK_FRAME;
    L.sent_count = 0;
    L.done = L.started = L.finished = 0;
    L.active = true;
}

/* The link frame's next event: 1..n a strobe, n + 1 the end of the last transfer. 0 with none. */
static unsigned link_step(void) {
    if (!L.active)
        return 0;
    if (L.done > L.count) {
        L.active = false;
        L.sync = true;
        return 0;
    }
    const unsigned k = ++L.done, n = L.count;
    /* The transfer the previous strobe started ended by itself: one still running when the drive
     * moves on had the drive's byte change under it, so neither side keeps it. */
    if (k >= 2 && L.finished != k - 1 && L.started == k - 1 && cdbl_chip_sci0_transmitting()) {
        cdbl_chip_sci0_spoil();
        if (L.sent_count)
            --L.sent_count;
    }
    if (k <= n) {
        L.sync = L.strobes[k - 1].comsync;
        cdbl_chip_pin_pulse(3, true); /* COMREQ, input capture B of ITU3 */
    } else {
        L.active = false;
        L.sync = true;
    }
    return k;
}

void cdbl_link_transmitted(uint8_t byte) {
    if (L.active && L.sent_count < sizeof L.sent)
        L.sent[L.sent_count++] = byte;
    L.started = L.done;
}

/* The byte the drive has out for its last strobe, ff with no link frame running. */
uint8_t cdbl_link_incoming(void) {
    if (!L.active || L.done == 0 || L.done > L.count)
        return 0xff;
    return L.strobes[L.done - 1].byte;
}
#undef L

/* The disc drive, answering the SH-1's link commands by itself on the board's clock. Every sector
 * period at the current speed it starts a link frame with its report, its strobes a fixed number of
 * cycles apart; with the tray open or no disc, every IDLE_FRAME_CYCLES instead, as a JVC ENR-013A
 * does. A command takes effect when its link frame ends: seeks, reads and ring seeks arrive after a
 * fixed latency, reporting seeking until then, a read a few frames before its frame address. While
 * reading the drive hands each sector to the decoder input before the report of the next link frame,
 * and sends a subcode block of 98 frames evenly over the period. disc.h of the original has the full
 * account of what is unconfirmed on a real drive. */
#define D cdbl.drive
enum {
    /* A sector at single speed, 1/75 s of 20 MHz; strobes 200 us apart (a guess: a byte takes 3200
     * cycles); a seek's latency; frames a scan moves; frames before a read's address where it lands
     * (as Ymir's drive); the idle link frame period and how long a closed empty tray looks for a disc
     * (a JVC ENR-013A's). */
    SECTOR_CYCLES = 266667, STROBE_CYCLES = 4000, SEEK_CYCLES = 1333333, SCAN_FRAMES = 15, LANDING_FRAMES = 4,
    IDLE_FRAME_CYCLES = 332520, SEARCH_CYCLES = 64000000,
    FIRST_TRACK_START = 150, LAST_FRAME_ADDRESS = 99 * 4500 + 59 * 75 + 74,
    BLOCK_FRAMES = 98, OPEN_REPORTS = 3, CLOSED_REPORTS = 2,
};
enum { M_TOC, M_PAUSED, M_PLAYING, M_SCANNING, M_STOPPED, M_OPEN, M_EMPTY, M_RING, M_SEARCH };
/* The report status bytes and the commands. */
enum { ST_SEARCH = 0x02, ST_TOC = 0x04, ST_STOPPED = 0x12, ST_SEEK = 0x22, ST_PLAYING = 0x36, ST_PAUSED = 0x46,
       ST_SCANNING = 0x56, ST_TRAY_OPEN = 0x80, ST_NO_DISC = 0x83, ST_RING = 0xb6 };
enum { CMD_NONE = 0x00, CMD_RING_SEEK = 0x02, CMD_TOC = 0x03, CMD_STOP = 0x04, CMD_STANDBY = 0x05, CMD_PLAY = 0x06,
       CMD_PAUSE = 0x08, CMD_SEEK = 0x09, CMD_SCAN_FORWARD = 0x0a, CMD_SCAN_BACKWARD = 0x0b, CMD_OPEN_TRAY = 0x0c };
enum { R_STATUS = 0, R_CONTROL = 1, R_TRACK = 2, R_INDEX = 3, R_RELATIVE = 4, R_ABSOLUTE = 8, RING_WORD = 1,
       RING_ADDRESS = 3, RING_BYTES = 6, SUM_BYTE = 11, PAYLOAD = 11 };
enum { C_BYTE = 0, C_ADDRESS = 1, C_INDEX = 4, C_BOUND = 5, C_TRACK = 8, C_SPEED = 10 };
/* The control/ADR byte's bit of a data track. */
enum { DATA_BIT = 0x40 };

CdblTracks cdbl_tracks;
/* The subcode the drive took last and its frame address; not state, as it is the disc's. */
static uint8_t taken_symbols[96];
static uint32_t taken_address;
static bool taken;

static inline uint8_t bcd(uint32_t value) { return (uint8_t)((value / 10) << 4 | value % 10); }
static inline unsigned from_bcd(uint8_t value) { return (unsigned)(value >> 4) * 10 + (value & 0x0f); }

/* The inverted sum of a link frame's payload, which each side sends. */
static uint8_t payload_sum(const uint8_t* bytes) {
    uint8_t sum = 0;
    for (unsigned i = 0; i < PAYLOAD; ++i)
        sum = (uint8_t)(sum + bytes[i]);
    return (uint8_t)~sum;
}

static void msf(uint8_t* p, uint32_t frame_address) {
    p[0] = bcd(frame_address / 4500);
    p[1] = bcd(frame_address / 75 % 60);
    p[2] = bcd(frame_address % 75);
}

/* The Q channel of a sector's subcode, bit 6 of each symbol, ten bytes and their CRC, which the disc
 * holds inverted. Copies the ten bytes to q when the CRC holds. */
static bool q_of(const uint8_t* symbols, uint8_t* q) {
    uint8_t bytes[12] = {0};
    for (unsigned i = 0; i < 96; ++i)
        bytes[i / 8] = (uint8_t)(bytes[i / 8] << 1 | (symbols[i] >> 6 & 1));
    unsigned crc = 0;
    for (unsigned i = 0; i < 10; ++i) {
        crc ^= (unsigned)bytes[i] << 8;
        for (int b = 0; b < 8; ++b)
            crc = (crc & 0x8000 ? crc << 1 ^ 0x1021 : crc << 1) & 0xffff;
    }
    if ((~crc & 0xffff) != ((unsigned)bytes[10] << 8 | bytes[11]))
        return false;
    memcpy(q, bytes, 10);
    return true;
}

/* The subcode of the sector at frame_address: the disc's, or zeros. */
static const uint8_t* symbols_at(uint32_t frame_address) {
    if (taken && taken_address == frame_address)
        return taken_symbols;
    if (!D.present || !cdbl_disc_subcode(frame_address, taken_symbols))
        memset(taken_symbols, 0, sizeof taken_symbols);
    taken_address = frame_address;
    taken = true;
    return taken_symbols;
}

void cdbl_drive_forget_subcode(void) { taken = false; }

static inline uint64_t period(void) { return SECTOR_CYCLES / D.speed; }
static inline bool idle(void) { return D.mode == M_OPEN || D.mode == M_SEARCH || D.mode == M_EMPTY; }
static inline uint64_t frame_period(void) { return idle() ? IDLE_FRAME_CYCLES : period(); }
static inline bool tray_opened(void) { return D.mode == M_OPEN && !D.closing; }

static uint64_t drive_due(void) {
    uint64_t at = D.next_tick;
    if (D.step_at && D.step_at < at) at = D.step_at;
    if (D.subcode_at && D.subcode_at < at) at = D.subcode_at;
    return at;
}

/* The state a closed tray starts in at power-on: paused at the first frame address at double speed,
 * or without a disc reporting none. */
static void drive_start(void) {
    D.mode = D.arrival = D.present ? M_PAUSED : M_EMPTY;
    D.position = D.target = FIRST_TRACK_START;
    D.speed = 2;
    D.toc_entry = 0;
    D.seeking = D.backward = false;
    D.seek_until = D.subcode_at = 0;
    D.unreported = 0;
    D.closing = false;
    D.unsearched = 0;
    D.search_until = 0;
    taken = false;
}

static void halt(int next) {
    /* A seek moves the position only as it arrives, so one cut short leaves it where it started. The
     * subcode block being sent ends here. */
    D.seeking = false;
    D.mode = (uint8_t)next;
    D.subcode_at = 0;
}

static void close_tray(void) {
    drive_start();
    /* Without a disc the drive first looks for one: 12 in two link frames, then 02, then no disc. */
    if (!D.present) {
        D.mode = D.arrival = M_SEARCH;
        D.unsearched = CLOSED_REPORTS;
    }
}

static void open_tray(void) {
    halt(M_OPEN);
    D.unreported = OPEN_REPORTS;
    D.closing = false;
    D.unsearched = 0;
    D.search_until = 0;
}

/* The drive's power-on state. The tray and the disc stay: an open tray reports open and a drive
 * without a disc none, their first link frame IDLE_FRAME_CYCLES away. */
static void drive_reset(uint64_t now) {
    const bool open = tray_opened();
    drive_start();
    if (open)
        D.mode = M_OPEN;
    D.step_at = 0;
    D.next_tick = now + frame_period();
}

/* Opens or closes the tray. The link frame due keeps its time. An opening is reported in three link
 * frames at the least: a tray closed before that still reports open, and starts after them. */
void cdbl_drive_set_tray(bool open) {
    if (open == tray_opened())
        return;
    if (!open) {
        if (D.unreported)
            D.closing = true;
        else
            close_tray();
    } else if (D.closing) {
        D.closing = false;
    } else {
        open_tray();
    }
    cdbl.drive_due = drive_due();
    cdbl_events_moved();
}

void cdbl_drive_set_disc(bool in) {
    D.present = in;
    taken = false;
}

bool cdbl_drive_tray_open(void) { return tray_opened(); }

static bool track_index(uint32_t position, unsigned* t) {
    *t = cdbl_tracks.count - 1;
    while (cdbl_tracks.start[*t] > position && *t)
        --*t;
    return true;
}

static void report(uint8_t* b) {
    memset(b, 0, CDBL_LINK_FRAME);
    if (D.seeking) {
        b[R_STATUS] = ST_SEEK;
    } else {
        switch (D.mode) {
        case M_TOC: {
            /* The lead-in, over and over: each track's start, then point A0 with the first track, A1
             * with the last, both BCD, and A2 with the lead-out. A0 takes the first track's control
             * byte, A1 and A2 the last track's, as Mednafen gives them. */
            b[R_STATUS] = ST_TOC;
            const unsigned n = cdbl_tracks.count, entry = D.toc_entry++ % (n + 3);
            if (entry < n) {
                b[R_CONTROL] = cdbl_tracks.control[entry];
                b[R_INDEX] = bcd(entry + 1);
                msf(&b[R_ABSOLUTE], cdbl_tracks.start[entry]);
            } else if (entry == n) {
                b[R_CONTROL] = cdbl_tracks.control[0];
                b[R_INDEX] = 0xa0;
                b[R_ABSOLUTE] = bcd(1);
            } else if (entry == n + 1) {
                b[R_CONTROL] = cdbl_tracks.control[n - 1];
                b[R_INDEX] = 0xa1;
                b[R_ABSOLUTE] = bcd(n);
            } else {
                b[R_CONTROL] = cdbl_tracks.control[n - 1];
                b[R_INDEX] = 0xa2;
                msf(&b[R_ABSOLUTE], cdbl_tracks.lead_out);
            }
            break;
        }
        case M_PAUSED: case M_PLAYING: case M_SCANNING:
            b[R_STATUS] = D.mode == M_PAUSED ? ST_PAUSED : D.mode == M_PLAYING ? ST_PLAYING : ST_SCANNING;
            /* A Q report of the position: the Q the disc holds there, or one built from the tracks
             * with no pregap but the first track's and no index above 1. */
            if (q_of(symbols_at(D.position), &b[R_CONTROL]))
                break;
            if (D.position >= cdbl_tracks.lead_out) {
                b[R_CONTROL] = cdbl_tracks.control[cdbl_tracks.count - 1];
                b[R_TRACK] = 0xaa;
                b[R_INDEX] = 1;
                msf(&b[R_RELATIVE], D.position - cdbl_tracks.lead_out);
            } else if (D.position < cdbl_tracks.start[0]) {
                b[R_CONTROL] = cdbl_tracks.control[0];
                b[R_TRACK] = 1;
                b[R_INDEX] = 0;
                msf(&b[R_RELATIVE], cdbl_tracks.start[0] - 1 - D.position);
            } else {
                unsigned t;
                track_index(D.position, &t);
                b[R_CONTROL] = cdbl_tracks.control[t];
                b[R_TRACK] = bcd(t + 1);
                b[R_INDEX] = 1;
                msf(&b[R_RELATIVE], D.position - cdbl_tracks.start[t]);
            }
            msf(&b[R_ABSOLUTE], D.position);
            break;
        case M_STOPPED:
            b[R_STATUS] = ST_STOPPED;
            break;
        /* These four with zeros after the status, as a JVC ENR-013A sends them. */
        case M_OPEN:
            b[R_STATUS] = ST_TRAY_OPEN;
            if (D.unreported)
                --D.unreported;
            break;
        case M_EMPTY:
            b[R_STATUS] = ST_NO_DISC;
            break;
        case M_SEARCH:
            if (D.unsearched) {
                b[R_STATUS] = ST_STOPPED;
                --D.unsearched;
            } else {
                b[R_STATUS] = ST_SEARCH;
            }
            break;
        case M_RING:
            b[R_STATUS] = ST_RING;
            b[RING_WORD] = (uint8_t)(D.ring_word >> 8);
            b[RING_WORD + 1] = (uint8_t)D.ring_word;
            b[RING_ADDRESS] = (uint8_t)(D.position >> 16);
            b[RING_ADDRESS + 1] = (uint8_t)(D.position >> 8);
            b[RING_ADDRESS + 2] = (uint8_t)D.position;
            memcpy(&b[RING_BYTES], D.ring_bytes, 4);
            break;
        }
    }
    b[SUM_BYTE] = payload_sum(b);
}

static void seek(uint32_t frame_address, int arrive, uint64_t now) {
    D.target = frame_address < LAST_FRAME_ADDRESS ? frame_address : LAST_FRAME_ADDRESS;
    D.arrival = (uint8_t)arrive;
    D.seeking = true;
    D.subcode_at = 0;
    D.seek_until = now + SEEK_CYCLES;
}

/* From frame_address up to bound, the first sector whose Q, of ADR 1, holds track and index or later
 * ones, as the firmware takes its target reached. Without one it is bound, or frame_address when
 * bound does not lie past it. */
static uint32_t index_frame(uint32_t frame_address, uint32_t bound, unsigned track, unsigned index) {
    const uint32_t from = frame_address < LAST_FRAME_ADDRESS ? frame_address : LAST_FRAME_ADDRESS;
    uint32_t end = bound > from ? bound : from;
    if (end > LAST_FRAME_ADDRESS)
        end = LAST_FRAME_ADDRESS;
    for (uint32_t at = from; at < end; ++at) {
        uint8_t q[10];
        if (q_of(symbols_at(at), q) && (q[0] & 0x0f) == 1 &&
            (from_bcd(q[1]) > track || (from_bcd(q[1]) == track && from_bcd(q[2]) >= index)))
            return at;
    }
    return end;
}

/* Where a read of the target arrives: LANDING_FRAMES before it, short of frame address 0. */
static uint32_t landing(void) {
    return D.target > LANDING_FRAMES ? D.target - LANDING_FRAMES : 0;
}

static void obey(uint64_t now) {
    /* A link frame the SH-1 did not answer in full carries no command. */
    if (cdbl.link.sent_count < CDBL_LINK_FRAME)
        return;
    const uint8_t* bytes = cdbl.link.sent;
    const uint8_t command = bytes[C_BYTE], speed_byte = bytes[C_SPEED];
#define ADDRESS_AT(at) ((uint32_t)bytes[at] << 16 | (uint32_t)bytes[(at) + 1] << 8 | bytes[(at) + 2])
    const uint32_t frame_address = ADDRESS_AT(C_ADDRESS);
    if (bytes[SUM_BYTE] != payload_sum(bytes) || command == CMD_NONE)
        return;
    /* An open tray obeys nothing until it closes, and a drive without a disc only the tray's opening. */
    if (D.mode == M_OPEN)
        return;
    if ((D.mode == M_EMPTY || D.mode == M_SEARCH) && command != CMD_OPEN_TRAY)
        return;
    /* A seek or play to a track's index above 1 goes to the first sector at or past the index. */
    uint32_t to = frame_address;
    const unsigned track = bytes[C_TRACK], index = bytes[C_INDEX];
    if ((command == CMD_PLAY || command == CMD_SEEK) && track && index > 1)
        to = index_frame(frame_address, ADDRESS_AT(C_BOUND), track, index);
#undef ADDRESS_AT
    /* Byte 10 is taken as the speed, 1 single and 2 double. */
    if (speed_byte == 1 || speed_byte == 2)
        D.speed = speed_byte;
    switch (command) {
    case CMD_RING_SEEK:
        /* Yabause's answer to a ring seek. */
        seek(frame_address, M_RING, now);
        D.ring_word = 0x44f1;
        memset(D.ring_bytes, 0x09, 4);
        break;
    case CMD_TOC:
        halt(M_TOC);
        D.toc_entry = 0;
        break;
    case CMD_STOP: case CMD_STANDBY:
        halt(M_STOPPED);
        break;
    case CMD_PLAY:
        seek(to, M_PLAYING, now);
        break;
    case CMD_PAUSE:
        halt(M_PAUSED);
        break;
    case CMD_SEEK:
        seek(to, M_PAUSED, now);
        break;
    case CMD_SCAN_FORWARD: case CMD_SCAN_BACKWARD:
        halt(M_SCANNING);
        D.backward = command == CMD_SCAN_BACKWARD;
        break;
    case CMD_OPEN_TRAY:
        open_tray();
        break;
    default:
        fail("unknown drive command", command);
        break;
    }
}

/* Whether the sector at frame_address is audio: from the first track's start to the lead-out, one
 * whose Q has the data bit clear, or without a readable Q one in a track whose control byte has. */
static bool audio_at(uint32_t frame_address) {
    if (frame_address < cdbl_tracks.start[0] || frame_address >= cdbl_tracks.lead_out)
        return false;
    uint8_t q[10];
    if (q_of(symbols_at(frame_address), q))
        return !(q[0] & DATA_BIT);
    unsigned t;
    track_index(frame_address, &t);
    return !(cdbl_tracks.control[t] & DATA_BIT);
}

static void deliver(uint32_t frame_address) {
    static uint8_t raw[2352];
    const bool audio = audio_at(frame_address);
    if (!D.present || !cdbl_disc_sector(frame_address, raw)) {
        /* Silence in an audio track, elsewhere the sync pattern and a mode 1 header. */
        memset(raw, 0, sizeof raw);
        if (!audio) {
            memset(raw + 1, 0xff, 10);
            msf(&raw[12], frame_address);
            raw[15] = 1;
        }
    }
    /* The samples go out from the play's frame address on: the sectors it lands on before are muted. */
    if (audio && frame_address >= D.target)
        cdbl_disc_audio(raw);
    /* Every sector reaches the decoder input: the interface finds its header and raises its flag. */
    memcpy(cdbl.iface.sector, raw + 12, CDBL_SECTOR_BYTES);
    cdbl.iface.sector_size = CDBL_SECTOR_BYTES;
    cdbl.iface.sector_taken = 0;
    cdbl.iface.regs[DECODER_STATUS / 2] = 0;
    iface_decoder_flags(HEADER_SYNC);
    iface_decoder_transfer();
}

/* The subcode block's frames that are due: frame k comes k/98 of the sector period into the block.
 * The two sync frames leave the last symbol on the lines. The interface holds each frame's symbol and
 * raises its flag, with the block start's on a block's first frame. */
static void frames(uint64_t now) {
    for (D.subcode_at = 0; D.block_frame < BLOCK_FRAMES; ++D.block_frame) {
        const uint64_t at = D.block_at + D.block_period * D.block_frame / BLOCK_FRAMES;
        if (at > now) {
            D.subcode_at = at;
            break;
        }
        cdbl.iface.regs[SUBCODE / 2] = D.block[D.block_frame < 96 ? D.block_frame : 95];
        iface_decoder_flags(D.block_frame == 0 ? (uint16_t)(SUBCODE_SYNC | SUBCODE_BLOCK) : (uint16_t)SUBCODE_SYNC);
    }
}

static void stream(uint32_t frame_address, uint64_t now) {
    memcpy(D.block, symbols_at(frame_address), sizeof D.block);
    D.block_at = now;
    D.block_period = period();
    D.block_frame = 0;
    frames(now);
}

static void tick(uint64_t now) {
    /* A tray closed before the drive had reported it open: the link frames have, so it closes. */
    if (D.closing && !D.unreported)
        close_tray();
    /* The search starts with its first link frame of 02 and ends SEARCH_CYCLES from it. */
    if (D.mode == M_SEARCH && !D.unsearched) {
        if (!D.search_until)
            D.search_until = now + SEARCH_CYCLES;
        if (now >= D.search_until) {
            D.mode = D.arrival = M_EMPTY;
            D.search_until = 0;
        }
    }
    /* A seek arrives with no other motion in that period. */
    if (D.seeking) {
        if (now >= D.seek_until) {
            D.seeking = false;
            D.position = D.arrival == M_PLAYING ? landing() : D.target;
            D.mode = D.arrival;
        }
    } else if (D.mode == M_PLAYING) {
        /* Past the lead-out too: a disc can hold sectors there, as disc authentication's ring. */
        deliver(D.position);
        stream(D.position, now);
        if (D.position < LAST_FRAME_ADDRESS)
            ++D.position;
    } else if (D.mode == M_SCANNING) {
        if (D.backward)
            D.position -= D.position < SCAN_FRAMES ? D.position : SCAN_FRAMES;
        else
            D.position = D.position + SCAN_FRAMES < LAST_FRAME_ADDRESS ? D.position + SCAN_FRAMES : LAST_FRAME_ADDRESS;
    }
    uint8_t bytes[CDBL_LINK_FRAME];
    report(bytes);
    if (!cdbl.link.active) {
        link_start(bytes);
        link_step();
        D.step_at = now + STROBE_CYCLES;
    }
}

static void drive_act(void) {
    const uint64_t now = cdbl.chip.clock;
    if (D.step_at && now >= D.step_at) {
        const unsigned k = link_step();
        if (k == 0 || k > CDBL_LINK_FRAME) {
            D.step_at = 0;
            if (k)
                obey(now);
        } else {
            D.step_at = now + STROBE_CYCLES;
        }
    }
    if (D.subcode_at && now >= D.subcode_at)
        frames(now);
    if (now >= D.next_tick) {
        tick(now);
        D.next_tick += frame_period();
    }
}
#undef D

static void advance_events(uint64_t elapsed) {
    const uint64_t end = cdbl.chip.clock + elapsed;
    for (;;) {
        /* The devices' events in time order: SCI0's transfer ends, SCI1's transmitter and the drive's
         * actions, in that order at one cycle. */
        int which = 0;
        uint64_t next = 0;
#define CONSIDER(due, kind) do { const uint64_t d_ = (due); if (d_ && (!next || d_ < next)) { next = d_; which = (kind); } } while (0)
        CONSIDER(cdbl_chip_sci0_due(), 1);
        CONSIDER(cdbl_chip_sci1_due(), 2);
        CONSIDER(cdbl.drive_due, 3);
#undef CONSIDER
        if (!next || next > end) {
            cdbl.device_due = next ? next : ~(uint64_t)0;
            break;
        }
        if (next > cdbl.chip.clock)
            cdbl_chip_advance(next - cdbl.chip.clock);
        if (which == 1) {
            cdbl_chip_sci0_finish();
        } else if (which == 2) {
            cdbl_chip_sci1_act();
        } else {
            drive_act();
            cdbl.drive_due = drive_due();
            if (cdbl.drive_due && cdbl.drive_due <= cdbl.chip.clock) {
                fail("the drive did not move its next action on", 0);
                cdbl.drive_due = cdbl.chip.clock + SECTOR_CYCLES;
            }
        }
    }
    if (end > cdbl.chip.clock)
        cdbl_chip_advance(end - cdbl.chip.clock);
}

/* Cycles until the next timer event, SCI event whose interrupt is enabled, the drive's next action,
 * or the interrupt controller's decision on a request above SR's mask; 0 for none. */
static uint64_t next_event(void) {
    uint64_t best = 0;
    unsigned vector = 0;
    uint64_t deciding = 0;
    cdbl_chip_interrupt_request(&vector, (cdbl.cpu.sr & CDBL_SR_I) >> 4, &deciding);
    const uint64_t dues[] = {cdbl_chip_timer_event(), cdbl.drive_due, cdbl_chip_sci0_event(), cdbl_chip_sci1_event(),
                             deciding};
    for (unsigned i = 0; i < sizeof dues / sizeof dues[0]; ++i)
        if (dues[i] && (!best || dues[i] - cdbl.chip.clock < best))
            best = dues[i] - cdbl.chip.clock;
    return best;
}

/* The bus. */

/* A misaligned CPU access goes ahead at the address with its low bits cleared, and the address error
 * follows the instruction (section 4.3). The first in an instruction is taken, and none from an
 * address error's own stacking. */
static void address_fault(int master, uint32_t address) {
    if (master != CDBL_CPU) {
        fail("DMA address error", address);
        return;
    }
    if (cdbl.cpu_fault || cdbl.in_fault_entry)
        return;
    cdbl.cpu_fault = true;
    cdbl_cpu_request_check();
}

static uint32_t load_decoded(uint32_t address, unsigned size, int master) {
    const Target t = decode(address, size);
    switch (t.device) {
    case T_ROM: return big(&Rom[t.offset], size);
    case T_BUFFER: return big(&cdbl.buffer[t.offset], size);
    case T_PROBE: return big(&cdbl.probe[t.offset], size);
    case T_INTERFACE:
        /* A 16-bit device: a longword is two word cycles, a byte one lane of a word. */
        if (size == 4)
            return (uint32_t)iface_read(t.offset) << 16 | iface_read(t.offset + 2);
        else {
            const uint16_t word = iface_read(t.offset & ~1u);
            return size == 2 ? word : (t.offset & 1) ? word & 0xff : word >> 8;
        }
    case T_CARD: case T_CARD_ROM: return floating(size);
    case T_MODULES:
        /* A longword in the 8-bit module space is an address error. It reads byte by byte. */
        if (size == 4 && t.offset < CDBL_MODULE_16_BIT)
            address_fault(master, address);
        return cdbl_chip_read(t.offset, size);
    case T_RAM: return big(&cdbl.ram[t.offset], size);
    }
    fail("unmapped read", address);
    return floating(size);
}

static void store_decoded(uint32_t address, unsigned size, uint32_t value, int master) {
    const Target t = decode(address, size);
    switch (t.device) {
    case T_BUFFER: put(&cdbl.buffer[t.offset], size, value); return;
    case T_PROBE: put(&cdbl.probe[t.offset], size, value); return;
    case T_INTERFACE:
        if (size == 4) {
            iface_write(t.offset, (uint16_t)(value >> 16), 0xffff);
            iface_write(t.offset + 2, (uint16_t)value, 0xffff);
        } else if (size == 2) {
            iface_write(t.offset, (uint16_t)value, 0xffff);
        } else {
            iface_write(t.offset & ~1u, (uint16_t)((t.offset & 1) ? value & 0xff : (value & 0xff) << 8),
                        (t.offset & 1) ? 0x00ff : 0xff00);
        }
        cdbl_cpu_request_check();
        return;
    case T_CARD: return;
    case T_MODULES:
        if (size == 4 && t.offset < CDBL_MODULE_16_BIT)
            address_fault(master, address);
        cdbl_chip_write(t.offset, size, value);
        return;
    case T_RAM: put(&cdbl.ram[t.offset], size, value); return;
    case T_ROM: fail("write to the mask ROM", address); return;
    case T_CARD_ROM: fail("write to the card ROM", address); return;
    }
    fail("unmapped write", address);
}

/* The executing instruction's data access passes its states on the clock, as does an access of an
 * entry. */
static void pass_access(uint32_t address, unsigned size, bool write) {
    if (!cdbl.entering)
        cdbl_pipe_access();
    const Target t = decode(address, size);
    advance(bus_states(&t, address, size, write));
}

uint32_t cdbl_load(uint32_t address, unsigned size, int master) {
    if (address & (size - 1)) {
        address_fault(master, address);
        address &= ~(size - 1);
    }
    if (cdbl.timing && master == CDBL_CPU)
        pass_access(address, size, false);
    if (cdbl_chip_break_armed())
        cdbl_chip_break_on(address, master == CDBL_DMA, false, false, size);
    return load_decoded(address, size, master);
}

void cdbl_store(uint32_t address, unsigned size, uint32_t value, int master) {
    if (address & (size - 1)) {
        address_fault(master, address);
        address &= ~(size - 1);
    }
    if (cdbl.timing && master == CDBL_CPU)
        pass_access(address, size, true);
    if (cdbl_chip_break_armed())
        cdbl_chip_break_on(address, master == CDBL_DMA, false, true, size);
    store_decoded(address, size, value, master);
}

uint16_t cdbl_fetch(uint32_t pc) {
    /* cdbl_address_error has taken a fetch from an odd address or the on-chip modules here. */
    const Target t = decode(pc, 2);
    switch (t.device) {
    case T_ROM: return (uint16_t)big(&Rom[t.offset], 2);
    case T_BUFFER: return (uint16_t)big(&cdbl.buffer[t.offset], 2);
    case T_RAM: return (uint16_t)big(&cdbl.ram[t.offset], 2);
    }
    fail("instruction fetch", pc);
    return 0x0009; /* NOP */
}

bool cdbl_fetch_break(uint32_t pc) {
    return cdbl_chip_break_armed() && cdbl_chip_break_on(pc, false, true, false, 2);
}

unsigned cdbl_address_error(uint32_t pc) {
    unsigned vector = 0;
    if (cdbl.cpu_fault) {
        cdbl.cpu_fault = false;
        vector = 9;
    } else if (cdbl.chip.dma_fault && cdbl_chip_take_dma_fault()) {
        vector = 10;
    } else if ((pc & 1) || decode(pc, 2).device == T_MODULES) {
        /* A fetch from an odd address or from the on-chip modules (Table 4.5). */
        cdbl_fetch_break(pc);
        vector = 9;
    }
    cdbl.taking_fault = vector != 0;
    return vector;
}

/* A run ends at the boundary where its cycles have passed, or in SLEEP; a failed board stops. */
bool cdbl_boundary(void) {
    return cdbl.chip.clock >= cdbl.run_end || cdbl_cpu_sleeping() || cdbl.failed;
}

static void start_timing(uint32_t pc, uint16_t opcode, bool slot) {
    const Target t = decode(pc, 2);
    const bool bus = cdbl_pipe_bus_fetch(pc, wide_fetch(&t));
    cdbl_pipe_begin(opcode, bus);
    cdbl.timing = true;
    cdbl.in_slot = slot;
    cdbl.timed_pc = pc;
    if (bus)
        advance(bus_states(&t, pc, 2, false));
}

void cdbl_executing(uint32_t pc, uint16_t opcode, bool slot) {
    cdbl.in_fault_entry = false;
    /* SLEEP executes once more as its wake-up's handler returns, where the chip goes on from the
     * instruction after it: that pass takes no time. */
    if (opcode == 0x001b && cdbl.cpu.sleep == SLEEP_WOKEN)
        return;
    start_timing(pc, opcode, slot);
}

void cdbl_completed(bool branched) {
    if (!cdbl.timing)
        return;
    cdbl.timing = false;
    /* A BT or BF that branches and TRAPA have fetched the two instructions after them. */
    if (cdbl_pipe_overruns(branched))
        for (uint32_t pc = cdbl.timed_pc + 2; pc != cdbl.timed_pc + 6; pc += 2) {
            const Target t = decode(pc, 2);
            const bool bus = cdbl_pipe_bus_fetch(pc, wide_fetch(&t));
            cdbl_pipe_overrun(bus);
            if (bus)
                advance(bus_states(&t, pc, 2, false));
        }
    const uint64_t rest = cdbl_pipe_finish(cdbl.chip.clock, branched, cdbl.in_slot);
    if (rest)
        advance(rest);
}

unsigned cdbl_interrupt_request(unsigned* vector) {
    const unsigned mask = (cdbl.cpu.sr & CDBL_SR_I) >> 4;
    for (;;) {
        uint64_t deciding = 0;
        const unsigned level = cdbl_chip_interrupt_request(vector, mask, &deciding);
        if (!deciding)
            return level;
        /* In SLEEP with nothing else to accept, the clock passes the controller's decision. */
        if (level <= mask && cdbl_cpu_sleeping()) {
            advance(deciding - cdbl.chip.clock);
            continue;
        }
        /* The request is looked at again at the next boundary. */
        cdbl_cpu_request_check();
        return level;
    }
}

void cdbl_entry_started(bool illegal, uint32_t pc, bool woke) {
    if (woke)
        advance(WAKE_STATES);
    if (illegal) {
        start_timing(pc, TRAPA_OPCODE, false);
        return;
    }
    /* The fetch from the code the entry leaves, a bus cycle whatever was fetched before it. */
    const Target t = decode(pc, 2);
    const unsigned states = bus_states(&t, pc, 2, false);
    advance(states ? states : 1);
    cdbl.timing = cdbl.entering = true;
}

void cdbl_entry_completed(void) {
    if (!cdbl.timing)
        return;
    if (!cdbl.entering) {
        cdbl_completed(true);
        return;
    }
    cdbl.timing = cdbl.entering = false;
    advance(ENTRY_STATES);
}

void cdbl_interrupt_accepted(unsigned vector) {
    cdbl_chip_interrupt_accepted(vector);
    cdbl_pipe_flush();
}

void cdbl_exception_entered(unsigned vector) {
    (void)vector;
    /* An address error's entry ignores the address errors its own stacking raises. */
    cdbl.in_fault_entry = cdbl.taking_fault;
    cdbl.taking_fault = false;
    cdbl_pipe_flush();
}

/* The board's interface for cdb_lle.c. */

void cdbl_init(const uint8_t* rom) {
    Rom = rom;
    cdbl_cpu_init();
}

/* A reset: memory keeps its contents. The CPU's registers, the modules and the devices reset, and the
 * drive starts again at the clock, which the reset sets to 0. */
void cdbl_reset(void) {
    cdbl.failed = false;
    cdbl_chip_reset();
    iface_reset();
    memset(&cdbl.link, 0, sizeof cdbl.link);
    cdbl.link.sync = true;
    drive_reset(cdbl.chip.clock);
    cdbl.drive_due = drive_due();
    cdbl_events_moved();
    cdbl.cpu_fault = cdbl.taking_fault = cdbl.in_fault_entry = false;
    memset(&cdbl.pipe, 0, sizeof cdbl.pipe);
    cdbl.timing = cdbl.entering = false;
    cdbl_cpu_reset();
}

void cdbl_power(void) {
    memset(&cdbl, 0, sizeof cdbl);
    cdbl.drive.present = true;
    cdbl_reset();
}

/* Runs the board until its clock reaches end. A SLEEP with nothing to accept passes the time to the
 * next event. */
void cdbl_run_until(uint64_t end) {
    while (cdbl.chip.clock < end && !cdbl.failed) {
        cdbl.run_end = end;
        cdbl_cpu_run();
        if (cdbl.chip.clock < end && cdbl_cpu_sleeping()) {
            const uint64_t next = next_event(), left = end - cdbl.chip.clock;
            advance(next && next < left ? next : left);
        }
    }
}

/* After a state load: what depends on the disc and the device events is found again. */
void cdbl_loaded(void) {
    cdbl_chip_loaded();
    cdbl.timing = cdbl.entering = false;
    cdbl.drive_due = drive_due();
    taken = false;
    cdbl_events_moved();
}
