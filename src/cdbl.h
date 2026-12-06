/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The low-level CD block: the SH-1 board running the CD block's own firmware, a C port of
 * LysergicWarp's BSD-3 CD block emulator (cdbl_sh1.c has its notice). Internal to cdbl_*.c and
 * cdb_lle.c. */
#ifndef CDBL_H
#define CDBL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum { CDBL_SR_T = 0x001, CDBL_SR_S = 0x002, CDBL_SR_I = 0x0f0, CDBL_SR_Q = 0x100, CDBL_SR_M = 0x200,
       CDBL_SR_FLAGS = 0x3f3 };
enum { SLEEP_AWAKE, SLEEP_WAITING, SLEEP_WOKEN };
/* Who makes a bus access: the CPU, or the DMAC. */
enum { CDBL_CPU, CDBL_DMA };
/* The on-chip modules' 512 bytes, the 16-bit modules from offset 0x100 and the 8-bit ones below. */
enum { CDBL_MODULE_SPACE = 0x200, CDBL_MODULE_16_BIT = 0x100 };
enum { CDBL_REQUEST_SOURCES = 30, CDBL_FIFO_WORDS = 6, CDBL_PORT_WORDS = 16, CDBL_LINK_FRAME = 13,
       CDBL_SECTOR_BYTES = 2340 };

typedef struct {
    uint32_t pc, pr, sr, mach, macl, r[16], gbr, vbr, ea;
    /* The branch target while the next instruction is in its delay slot, else 0, as in MAME. */
    uint32_t delay;
    uint8_t sleep;
    /* The instruction just fetched holds interrupts off (Table 4.9); a check it put off; interrupts to
     * evaluate after the instruction, outside a delay slot. */
    bool holding, recheck, test_irq;
} CdblCpu;

typedef struct {
    /* The address of the instruction the last fetch brought with it, 0 for none. */
    uint32_t paired;
    /* The cycle the multiplier is busy until. */
    uint64_t multiplier_end;
    /* The register the last instruction loaded in a slot without a fetch's bus cycle, 1..17, 0 none. */
    uint8_t loaded;
    uint16_t shape;
    bool fetched, waits;
    unsigned fetches, accesses;
} CdblPipe;

typedef struct {
    uint8_t tcr, tior, tier, tsr, read_ones;
    uint16_t tcnt, gra, grb, bra, brb;
} CdblTimer;

typedef struct {
    uint32_t sar, dar;
    uint16_t tcr, chcr;
    bool te_read;
} CdblDma;

typedef struct {
    uint8_t smr, brr, scr, tdr, ssr, rdr, read_ones;
    bool transmitting;
    uint64_t end;
    uint8_t incoming;
} CdblSci0;

typedef struct {
    uint8_t smr, brr, scr, tdr, ssr, rdr, read_ones;
    uint64_t tdre_check, end;
    bool queued;
    uint64_t queued_tdre_check, queued_length;
} CdblSci1;

typedef struct {
    uint8_t regs[0x200];
    CdblTimer timer[5];
    CdblDma dma[4];
    uint16_t dmaor;
    uint8_t dmaor_read_ones;
    bool dma_fault, user_break;
    CdblSci0 sci0;
    CdblSci1 sci1;
    bool irq_line[8], irq_latched[8];
    uint32_t requesting;
    uint64_t requested_at[CDBL_REQUEST_SOURCES];
    bool servicing;
    uint64_t clock;
    bool row_open;
    uint32_t row_address;
    uint8_t shifts[5], stale_shifts;
    uint64_t timers_seen, timers_due;
} CdblChip;

typedef struct {
    uint16_t regs[16], command[4], response[4], hirq;
    /* The FIFO's words in order, and the last CDBL_FIFO_WORDS written by position. */
    uint16_t port[CDBL_PORT_WORDS];
    unsigned port_head, port_count;
    uint16_t storage[CDBL_FIFO_WORDS];
    unsigned read_at, write_at;
    bool servicing;
    uint8_t sector[CDBL_SECTOR_BYTES];
    unsigned sector_size, sector_taken;
} CdblIface;

typedef struct {
    bool comsync;
    uint8_t byte;
} CdblStrobe;

typedef struct {
    CdblStrobe strobes[CDBL_LINK_FRAME];
    unsigned count;
    uint8_t sent[CDBL_LINK_FRAME + 3];
    unsigned sent_count;
    unsigned done, started, finished;
    bool active, sync;
} CdblLink;

typedef struct {
    uint8_t mode, arrival;
    bool present;
    unsigned unreported;
    bool closing;
    unsigned unsearched;
    uint64_t search_until;
    uint16_t ring_word;
    uint8_t ring_bytes[4];
    uint8_t block[96];
    uint64_t block_at, block_period, subcode_at;
    unsigned block_frame;
    uint32_t position, target;
    uint64_t next_tick, step_at, seek_until;
    unsigned speed, toc_entry;
    bool seeking, backward;
} CdblDrive;

/* Everything a run depends on, saved and loaded whole. */
typedef struct {
    CdblCpu cpu;
    CdblPipe pipe;
    CdblChip chip;
    CdblIface iface;
    CdblLink link;
    CdblDrive drive;
    uint8_t ram[0x1000];
    uint8_t buffer[0x80000];
    uint8_t probe[2];
    /* An instruction's or an entry's time is passing, in a delay slot, or an interrupt's or address
     * error's entry; the address of what is timed. */
    bool timing, in_slot, entering;
    uint32_t timed_pc;
    uint64_t drive_due, device_due, run_end;
    /* The clock the SH-2's time has reached (cdb_lle.c). */
    uint64_t lle_due;
    bool cpu_fault, taking_fault, in_fault_entry;
    bool failed;
} Cdbl;

extern Cdbl cdbl;

/* cdbl_sh1.c */
void cdbl_cpu_init(void);
void cdbl_cpu_reset(void);
void cdbl_cpu_run(void);
static inline void cdbl_cpu_request_check(void) { cdbl.cpu.test_irq = true; }
static inline bool cdbl_cpu_sleeping(void) { return cdbl.cpu.sleep == SLEEP_WAITING; }
bool cdbl_pipe_fits(uint64_t now);
bool cdbl_pipe_bus_fetch(uint32_t pc, bool wide);
void cdbl_pipe_begin(uint16_t opcode, bool bus);
bool cdbl_pipe_overruns(bool branched);
uint64_t cdbl_pipe_finish(uint64_t now, bool branched, bool slot);
static inline void cdbl_pipe_access(void) { ++cdbl.pipe.accesses; }
static inline void cdbl_pipe_overrun(bool bus) { if (bus) ++cdbl.pipe.fetches; }
static inline void cdbl_pipe_flush(void) { cdbl.pipe.paired = 0; cdbl.pipe.loaded = 0; }

/* cdbl_board.c: the bus and the CPU's hooks. */
uint32_t cdbl_load(uint32_t address, unsigned size, int master);
void cdbl_store(uint32_t address, unsigned size, uint32_t value, int master);
uint16_t cdbl_fetch(uint32_t pc);
bool cdbl_boundary(void);
void cdbl_executing(uint32_t pc, uint16_t opcode, bool slot);
void cdbl_completed(bool branched);
unsigned cdbl_interrupt_request(unsigned *vector);
void cdbl_interrupt_accepted(unsigned vector);
void cdbl_exception_entered(unsigned vector);
void cdbl_entry_started(bool illegal, uint32_t pc, bool woke);
void cdbl_entry_completed(void);
unsigned cdbl_address_error(uint32_t pc);
bool cdbl_fetch_break(uint32_t pc);
/* The board's wiring the on-chip modules read, and its devices. */
static inline bool cdbl_test_level(void) { return true; }
static inline bool cdbl_pc0_high(void) { return false; }
static inline bool cdbl_link_comsync(void) { return cdbl.link.sync; }
static inline bool cdbl_link_timed(void) { return true; }
static inline void cdbl_events_moved(void) { cdbl.device_due = 0; }
void cdbl_link_transmitted(uint8_t byte);
uint8_t cdbl_link_incoming(void);
static inline void cdbl_link_received(void) { cdbl.link.finished = cdbl.link.started; }
void cdbl_iface_service(void);

/* cdbl_sh7034.c */
void cdbl_chip_reset(void);
void cdbl_chip_loaded(void);
void cdbl_chip_settle(void);
uint32_t cdbl_chip_read(unsigned offset, unsigned size);
void cdbl_chip_write(unsigned offset, unsigned size, uint32_t value);
unsigned cdbl_chip_long_wait_states(bool area6);
unsigned cdbl_chip_area1_states(uint32_t address, bool write);
void cdbl_chip_left_area1(void);
unsigned cdbl_chip_interrupt_request(unsigned *vector, unsigned mask, uint64_t *deciding);
void cdbl_chip_interrupt_accepted(unsigned vector);
void cdbl_chip_set_irq(unsigned irq, bool asserted);
bool cdbl_chip_break_armed(void);
bool cdbl_chip_break_on(uint32_t address, bool by_dma, bool fetch, bool write, unsigned size);
void cdbl_chip_pin_pulse(unsigned channel, bool b);
bool cdbl_chip_captures_falling(unsigned channel, bool b);
void cdbl_chip_timers_advance(uint64_t end);
uint64_t cdbl_chip_timer_event(void);
bool cdbl_chip_dreq(unsigned channel, uint16_t *word);
bool cdbl_chip_take_dma_fault(void);
bool cdbl_chip_sci0_transmitting(void);
void cdbl_chip_sci0_spoil(void);
uint64_t cdbl_chip_sci0_due(void);
uint64_t cdbl_chip_sci0_event(void);
void cdbl_chip_sci0_retime(void);
bool cdbl_chip_sci0_complete(uint8_t received);
void cdbl_chip_sci0_finish(void);
uint64_t cdbl_chip_sci1_due(void);
uint64_t cdbl_chip_sci1_event(void);
void cdbl_chip_sci1_act(void);
/* An on-chip module's register access takes three states (Table 8.4). */
enum { CDBL_MODULE_STATES = 3 };

static inline void cdbl_chip_advance(uint64_t elapsed) {
    const uint64_t end = cdbl.chip.clock + elapsed;
    if (end < cdbl.chip.timers_due)
        cdbl.chip.clock = end;
    else
        cdbl_chip_timers_advance(end);
}

#endif
