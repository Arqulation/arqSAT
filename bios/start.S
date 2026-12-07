/* Copyright (c) 2026 Magnominus
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Power-on, the SCU interrupts' way into a game's handlers, and the jumps into a game. */

	.section .vectors, "ax"
	.global _start
_start:
	.long reset + 0x20000000, 0x06002000, reset + 0x20000000, 0x06002000

	/* This ROM's name, then its settings, which an emulator may change: bit 0 set, no intro. */
	.ascii "arqSAT open BIOS"
	.global _biosFlags
_biosFlags:
	.long 0

	/* Games start with GBR 0 and some read their DMA flags at GBR + 0xBB: they need bit 2 set. */
	.org 0xBB
	.byte 0x04

	/* The routines a disc's security code calls through the ROM, then ones a game may call (0x5F8:
	   unpacking, which this BIOS doesn't do). */
	.org 0x5E4
	.long returnNow, returnNow, returnNow, returnNow, returnNow, returnNow

	.text
	.align 2
returnNow:
	rts
	nop

/* 0x29C (CD init, under 0 failed) and 0x28C (its progress, over 0 still going): done at once. */
	.global _returnZero
_returnZero:
	rts
	mov #0, r0

/* Both SH-2s start here: BCR1's bit 15 is set on the slave. The master boots (its intro and shell on a
   stack at the top of the low work RAM, a disc from under IP.BIN's place, where nothing it loads goes);
   the slave goes where the master left it. */
reset:
	mov.l .Lbcr1, r0
	mov.l @r0, r0
	mov.l .Lslavebit, r1
	tst r1, r0
	bf slave
	mov.l .Lbootstack, r15
	mov.l .LbootMain, r0
	jsr @r0
	nop
1:	mov.l .Ldiscstack, r15
	mov.l .LbootDisc, r0
	jsr @r0
	nop
2:	mov.l .Lbootstack, r15
	mov.l .Lshell, r0
	jsr @r0
	nop
	bra 1b
	nop

	.global _cdPlayerEntry
_cdPlayerEntry:
	mov.l .Lbootstack, r15
	mov.l .LcdPlayer, r0
	jsr @r0
	nop
	bra 2b
	nop

/* The slave on the stack the game gave it (0x060002AC, else the one IP.BIN gave, else 0x06001000), set
   up by slaveMain, which returns where to go (0: nowhere yet), with interrupts on. */
slave:
	mov.l .Lslavesp, r0
	mov.l @r0, r15
	tst r15, r15
	bf 1f
	mov.l .Lslavestack, r0
	mov.l @r0, r15
	tst r15, r15
	bf 1f
	mov.l .Lslavedefault, r15
1:	mov.l .LslaveMain, r0
	jsr @r0
	nop
	stc sr, r1
	mov #0xF0, r2
	extu.b r2, r2
	not r2, r2
	and r2, r1
	ldc r1, sr
	tst r0, r0
	bf 2f
	bra _idle
	nop
	/* The console starts the slave's game code with the entry in r7 and every other register 0. */
2:	mov r0, r7
	mov #0, r0
	lds r0, pr
	lds r0, mach
	lds r0, macl
	mov #0, r1
	mov #0, r2
	mov #0, r3
	mov #0, r4
	mov #0, r5
	mov #0, r6
	mov #0, r8
	mov #0, r9
	mov #0, r10
	mov #0, r11
	mov #0, r12
	mov #0, r13
	jmp @r7
	mov #0, r14

	.align 2
.Lbcr1:		.long 0xFFFFFFE0
.Lslavebit:	.long 0x8000
.Lbootstack:	.long 0x00300000
.Ldiscstack:	.long 0x06002000
.Lslavesp:	.long 0x260002AC
.Lslavestack:	.long 0x26000BE0
.Lslavedefault:	.long 0x06001000
.LbootMain:	.long _bootMain
.LbootDisc:	.long _bootDisc
.Lshell:	.long _shell
.LcdPlayer:	.long _cdPlayer
.LslaveMain:	.long _slaveMain

/* An SCU interrupt (vectors 0x40-0x4D and 0x50-0x5F): r0 and the registers a handler may change kept
   on the stack with the SCU mask, the mask widened by the interrupt's and the SR its handler runs with
   set (PRIORITIES), its handler (0x06000900 + vector * 4) called, and all put back. */
	.global _interruptStubs
	.align 2
_interruptStubs:
	.irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
	mov.l r0, @-r15
	bra interrupt
	mov #\n, r0
	nop
	.endr

interrupt:
	mov.l r1, @-r15
	mov.l r2, @-r15
	mov.l r3, @-r15
	mov.l .Lmask, r1
	mov.l @r1, r2
	mov.l r2, @-r15
	mov.l r4, @-r15
	mov.l r5, @-r15
	mov.l r6, @-r15
	mov.l r7, @-r15
	sts.l pr, @-r15
	stc.l gbr, @-r15
	mov r0, r4
	shll2 r4
	mov.l .Lpriorities, r3
	add r4, r3
	mov.w @r3+, r6
	mov.w @r3, r3
	or r2, r3
	mov.l r3, @r1
	mov.l .Lims, r5
	mov.l r3, @r5
	mov.l .Lhandlers, r3
	add r4, r3
	mov.l @r3, r3
	ldc r6, sr
	jsr @r3
	nop
	mov #0xF0, r0
	extu.b r0, r0
	ldc r0, sr
	ldc.l @r15+, gbr
	lds.l @r15+, pr
	mov.l @r15+, r7
	mov.l @r15+, r6
	mov.l @r15+, r5
	mov.l @r15+, r4
	mov.l @r15+, r0
	mov.l .Lmask, r1
	mov.l r0, @r1
	mov.l .Lims, r1
	mov.l r0, @r1
	mov.l @r15+, r3
	mov.l @r15+, r2
	mov.l @r15+, r1
	mov.l @r15+, r0
	rte
	nop

	.align 2
.Lmask:		.long 0x06000348
.Lims:		.long 0x25FE00A0
.Lpriorities:	.long 0x06000A80
.Lhandlers:	.long 0x06000A00

/* The functions a game calls through the table at 0x06000200, with r2-r7 as the game left them: games
   written in assembly keep values in them across a call. */
	.macro kept f
	.global _\f\()Kept
	.align 2
_\f\()Kept:
	mov.l 1f, r1
	bra keep
	nop
	.align 2
1:	.long _\f
	.endm

	kept setPriorities
	kept setScuHandler
	kept getScuHandler
	kept setVector
	kept getVector
	kept changeClock
	kept takeSemaphore
	kept clearSemaphore
	kept setScuMask
	kept changeScuMask
	kept bupInit

keep:
	mov.l r2, @-r15
	mov.l r3, @-r15
	mov.l r4, @-r15
	mov.l r5, @-r15
	mov.l r6, @-r15
	mov.l r7, @-r15
	sts.l pr, @-r15
	jsr @r1
	nop
	lds.l @r15+, pr
	mov.l @r15+, r7
	mov.l @r15+, r6
	mov.l @r15+, r5
	mov.l @r15+, r4
	mov.l @r15+, r3
	rts
	mov.l @r15+, r2

/* enterGame(pc, sp): the BIOS's stack under IP.BIN cleared, every other register 0, VBR the master's
   vectors, interrupts on. */
	.global _enterGame
	.align 2
_enterGame:
	mov.l .Lstackfrom, r0
	mov.l .Lstackto, r1
	mov #0, r2
1:	mov.l r2, @r0
	add #4, r0
	cmp/hs r1, r0
	bf 1b
	mov r5, r15
	mov r4, r14
	mov #0, r0
	ldc r0, gbr
	lds r0, mach
	lds r0, macl
	lds r0, pr
	mov.l .Lvbr, r1
	ldc r1, vbr
	mov #0, r1
	mov #0, r2
	mov #0, r3
	mov #0, r4
	mov #0, r5
	mov #0, r6
	mov #0, r7
	mov #0, r8
	mov #0, r9
	mov #0, r10
	mov #0, r11
	mov #0, r12
	mov #0, r13
	ldc r0, sr
	jmp @r14
	mov #0, r14

	.align 2
.Lvbr:		.long 0x06000000
.Lstackfrom:	.long 0x26001000
.Lstackto:	.long 0x26002000

	.global _idle
_idle:
	bra _idle
	nop

/* The third-party notices, kept in the ROM. */
	.section .rodata
	.incbin "NOTICE"
	.byte 0
