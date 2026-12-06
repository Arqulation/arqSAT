/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The low-level CD block's SH-1 core and its pipeline timing. A C port of LysergicWarp's CD block
 * emulator (https://github.com/LysergicWarp/Sega-Saturn-CDB-Emulator, commit 303de90),
 * src/cpu/sh1.cpp, src/cpu/instructions.cpp and src/cpu/pipeline.cpp:
 *
 *   Copyright (c) 2026, LysergicWarp. BSD 3-Clause License.
 *
 * Its instruction handlers, their dispatch and the fetch/delay/execute loop derive from MAME
 * mame0289's SH core (src/devices/cpu/sh/sh.cpp, David Haywood; src/devices/cpu/sh/sh2.cpp,
 * Juergen Buchmueller, R. Belmont), BSD-3-Clause.
 *
 *   Redistribution and use in source and binary forms, with or without modification, are
 *   permitted provided that the following conditions are met:
 *   1. Redistributions of source code must retain the above copyright notice, this list of
 *      conditions and the following disclaimer.
 *   2. Redistributions in binary form must reproduce the above copyright notice, this list of
 *      conditions and the following disclaimer in the documentation and/or other materials
 *      provided with the distribution.
 *   3. Neither the name of the copyright holder nor the names of its contributors may be used to
 *      endorse or promote products derived from this software without specific prior written
 *      permission.
 *   THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR
 *   IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY
 *   AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR
 *   CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 *   CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 *   SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 *   THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR
 *   OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 *   POSSIBILITY OF SUCH DAMAGE.
 *
 * Section and table numbers are the SH7032/SH7034 Hardware Manual's (REJ09B0272-0700) unless they
 * name the Programming Manual. */
#include "cdbl.h"

#define S cdbl.cpu
#define SH_T CDBL_SR_T
#define SH_S CDBL_SR_S
#define SH_I CDBL_SR_I
#define SH_Q CDBL_SR_Q
#define SH_M CDBL_SR_M
#define SH_FLAGS CDBL_SR_FLAGS
#define test_irq cdbl.cpu.test_irq

static inline uint32_t reg_n(uint16_t opcode) { return (uint32_t)(opcode >> 8) & 15; }
static inline uint32_t reg_m(uint16_t opcode) { return (uint32_t)(opcode >> 4) & 15; }
static inline uint32_t bit(uint32_t value, unsigned n) { return (value >> n) & 1; }
static inline uint32_t rotl1(uint32_t x, unsigned s) { return x << s | x >> (32 - s); }
static inline uint32_t rotr1(uint32_t x, unsigned s) { return x >> s | x << (32 - s); }

/* The low bits of value as a two's complement number. */
static inline int32_t sext(uint32_t value, unsigned bits) {
    const uint32_t sign = (uint32_t)1 << (bits - 1);
    value &= ((uint32_t)1 << bits) - 1;
    return (int32_t)(value ^ sign) - (int32_t)sign;
}

static inline uint8_t rd8(uint32_t a) { return (uint8_t)cdbl_load(a, 1, CDBL_CPU); }
static inline uint16_t rd16(uint32_t a) { return (uint16_t)cdbl_load(a, 2, CDBL_CPU); }
static inline uint32_t rd32(uint32_t a) { return cdbl_load(a, 4, CDBL_CPU); }
static inline void wr8(uint32_t a, uint32_t v) { cdbl_store(a, 1, (uint8_t)v, CDBL_CPU); }
static inline void wr16(uint32_t a, uint32_t v) { cdbl_store(a, 2, (uint16_t)v, CDBL_CPU); }
static inline void wr32(uint32_t a, uint32_t v) { cdbl_store(a, 4, v, CDBL_CPU); }

static void ADD(uint32_t m, uint32_t n);
static void ADDI(uint32_t i, uint32_t n);
static void ADDC(uint32_t m, uint32_t n);
static void ADDV(uint32_t m, uint32_t n);
static void AND(uint32_t m, uint32_t n);
static void ANDI(uint32_t i);
static void ANDM(uint32_t i);
static void BF(uint32_t d);
static void BRA(uint32_t d);
static void BSR(uint32_t d);
static void BT(uint32_t d);
static void CLRMAC(void);
static void CLRT(void);
static void CMPEQ(uint32_t m, uint32_t n);
static void CMPGE(uint32_t m, uint32_t n);
static void CMPGT(uint32_t m, uint32_t n);
static void CMPHI(uint32_t m, uint32_t n);
static void CMPHS(uint32_t m, uint32_t n);
static void CMPPL(uint32_t n);
static void CMPPZ(uint32_t n);
static void CMPSTR(uint32_t m, uint32_t n);
static void CMPIM(uint32_t i);
static void DIV0S(uint32_t m, uint32_t n);
static void DIV0U(void);
static void DIV1(uint32_t m, uint32_t n);
static void EXTSB(uint32_t m, uint32_t n);
static void EXTSW(uint32_t m, uint32_t n);
static void EXTUB(uint32_t m, uint32_t n);
static void EXTUW(uint32_t m, uint32_t n);
static void JMP(uint32_t m);
static void JSR(uint32_t m);
static void LDCGBR(uint32_t m);
static void LDCVBR(uint32_t m);
static void LDCMGBR(uint32_t m);
static void LDCMVBR(uint32_t m);
static void LDSMACH(uint32_t m);
static void LDSMACL(uint32_t m);
static void LDSPR(uint32_t m);
static void LDSMMACH(uint32_t m);
static void LDSMMACL(uint32_t m);
static void LDSMPR(uint32_t m);
static void MAC_W(uint32_t m, uint32_t n);
static void MOV(uint32_t m, uint32_t n);
static void MOVBS(uint32_t m, uint32_t n);
static void MOVWS(uint32_t m, uint32_t n);
static void MOVLS(uint32_t m, uint32_t n);
static void MOVBL(uint32_t m, uint32_t n);
static void MOVWL(uint32_t m, uint32_t n);
static void MOVLL(uint32_t m, uint32_t n);
static void MOVBM(uint32_t m, uint32_t n);
static void MOVWM(uint32_t m, uint32_t n);
static void MOVLM(uint32_t m, uint32_t n);
static void MOVBP(uint32_t m, uint32_t n);
static void MOVWP(uint32_t m, uint32_t n);
static void MOVLP(uint32_t m, uint32_t n);
static void MOVBS0(uint32_t m, uint32_t n);
static void MOVWS0(uint32_t m, uint32_t n);
static void MOVLS0(uint32_t m, uint32_t n);
static void MOVBL0(uint32_t m, uint32_t n);
static void MOVWL0(uint32_t m, uint32_t n);
static void MOVLL0(uint32_t m, uint32_t n);
static void MOVI(uint32_t i, uint32_t n);
static void MOVWI(uint32_t d, uint32_t n);
static void MOVLI(uint32_t d, uint32_t n);
static void MOVBLG(uint32_t d);
static void MOVWLG(uint32_t d);
static void MOVLLG(uint32_t d);
static void MOVBSG(uint32_t d);
static void MOVWSG(uint32_t d);
static void MOVLSG(uint32_t d);
static void MOVBS4(uint32_t d, uint32_t n);
static void MOVWS4(uint32_t d, uint32_t n);
static void MOVLS4(uint32_t m, uint32_t d, uint32_t n);
static void MOVBL4(uint32_t m, uint32_t d);
static void MOVWL4(uint32_t m, uint32_t d);
static void MOVLL4(uint32_t m, uint32_t d, uint32_t n);
static void MOVA(uint32_t d);
static void MOVT(uint32_t n);
static void MULS(uint32_t m, uint32_t n);
static void MULU(uint32_t m, uint32_t n);
static void NEG(uint32_t m, uint32_t n);
static void NEGC(uint32_t m, uint32_t n);
static void NOP(void);
static void NOT(uint32_t m, uint32_t n);
static void OR(uint32_t m, uint32_t n);
static void ORI(uint32_t i);
static void ORM(uint32_t i);
static void ROTCL(uint32_t n);
static void ROTCR(uint32_t n);
static void ROTL(uint32_t n);
static void ROTR(uint32_t n);
static void RTS(void);
static void SETT(void);
static void SHAL(uint32_t n);
static void SHAR(uint32_t n);
static void SHLL(uint32_t n);
static void SHLL2(uint32_t n);
static void SHLL8(uint32_t n);
static void SHLL16(uint32_t n);
static void SHLR(uint32_t n);
static void SHLR2(uint32_t n);
static void SHLR8(uint32_t n);
static void SHLR16(uint32_t n);
static void STCSR(uint32_t n);
static void STCGBR(uint32_t n);
static void STCVBR(uint32_t n);
static void STCMSR(uint32_t n);
static void STCMGBR(uint32_t n);
static void STCMVBR(uint32_t n);
static void STSMACH(uint32_t n);
static void STSMACL(uint32_t n);
static void STSPR(uint32_t n);
static void STSMMACH(uint32_t n);
static void STSMMACL(uint32_t n);
static void STSMPR(uint32_t n);
static void SUB(uint32_t m, uint32_t n);
static void SUBC(uint32_t m, uint32_t n);
static void SUBV(uint32_t m, uint32_t n);
static void SWAPB(uint32_t m, uint32_t n);
static void SWAPW(uint32_t m, uint32_t n);
static void TAS(uint32_t n);
static void TST(uint32_t m, uint32_t n);
static void TSTI(uint32_t i);
static void TSTM(uint32_t i);
static void XOR(uint32_t m, uint32_t n);
static void XORI(uint32_t i);
static void XORM(uint32_t i);
static void XTRCT(uint32_t m, uint32_t n);
static void SLEEP(void);
static void op0010(uint16_t opcode);
static void op0011(uint16_t opcode);
static void op0110(uint16_t opcode);
static void op1000(uint16_t opcode);
static void op1100(uint16_t opcode);
static void execute_one_0000(uint16_t opcode);
static void execute_one_4000(uint16_t opcode);
static void execute_one(uint16_t opcode);
static void LDCMSR(uint16_t opcode);
static void LDCSR(uint16_t opcode);
static void RTE(void);
static void TRAPA(uint32_t i);

static void ADD(uint32_t m, uint32_t n) {
    S.r[n] += S.r[m];
}

/*  code                 cycles  t-bit
 *  0111 nnnn iiii iiii  1       -
 *  ADD     #imm,Rn
 */
static void ADDI(uint32_t i, uint32_t n) {
    S.r[n] += (uint32_t)(sext(i, 8));
}

/*  code                 cycles  t-bit
 *  0011 nnnn mmmm 1110  1       carry
 *  ADDC    Rm,Rn
 */
static void ADDC(uint32_t m, uint32_t n) {
    uint32_t tmp0, tmp1;

    tmp1 = S.r[n] + S.r[m];
    tmp0 = S.r[n];
    S.r[n] = tmp1 + (S.sr & SH_T);
    if (tmp0 > tmp1)
        S.sr |= SH_T;
    else
        S.sr &= ~SH_T;
    if (tmp1 > S.r[n])
        S.sr |= SH_T;
}

/*  code                 cycles  t-bit
 *  0011 nnnn mmmm 1111  1       overflow
 *  ADDV    Rm,Rn
 */
static void ADDV(uint32_t m, uint32_t n) {
    int32_t dest = (int32_t)(bit(S.r[n], 31));
    int32_t src = (int32_t)(bit(S.r[m], 31));
    src += dest;

    S.r[n] += S.r[m];

    int32_t ans = (int32_t)(bit(S.r[n], 31));
    ans += dest;

    if (src != 1) {
        if (ans == 1)
            S.sr |= SH_T;
        else
            S.sr &= ~SH_T;
    } else
        S.sr &= ~SH_T;
}

/*  code                 cycles  t-bit
 *  0010 nnnn mmmm 1001  1       -
 *  AND     Rm,Rn
 */
static void AND(uint32_t m, uint32_t n) {
    S.r[n] &= S.r[m];
}

/*  code                 cycles  t-bit
 *  1100 1001 iiii iiii  1       -
 *  AND     #imm,R0
 */
static void ANDI(uint32_t i) {
    S.r[0] &= i;
}

/*  code                 cycles  t-bit
 *  1100 1101 iiii iiii  1       -
 *  AND.B   #imm,@(R0,GBR)
 */
static void ANDM(uint32_t i) {
    S.ea = S.gbr + S.r[0];
    uint32_t temp = i & rd8(S.ea);
    wr8(S.ea, (uint8_t)(temp));
}

/*  code                 cycles  t-bit
 *  1000 1011 dddd dddd  3/1     -
 *  BF      disp8
 */
static void BF(uint32_t d) {
    if ((S.sr & SH_T) == 0) {
        uint32_t disp = (uint32_t)(sext(d, 8));
        S.pc = S.ea = S.pc + disp * 2 + 2;
    }
}

/*  code                 cycles  t-bit
 *  1010 dddd dddd dddd  2       -
 *  BRA     disp12
 */
static void BRA(uint32_t d) {
    uint32_t disp = (uint32_t)(sext(d, 12));

    S.delay = S.ea = S.pc + disp * 2 + 2;
}

/*  code                 cycles  t-bit
 *  1011 dddd dddd dddd  2       -
 *  BSR     disp12
 */
static void BSR(uint32_t d) {
    uint32_t disp = (uint32_t)(sext(d, 12));

    S.pr = S.pc + 2;
    S.delay = S.ea = S.pc + disp * 2 + 2;
}

/*  code                 cycles  t-bit
 *  1000 1001 dddd dddd  3/1     -
 *  BT      disp8
 */
static void BT(uint32_t d) {
    if ((S.sr & SH_T) != 0) {
        uint32_t disp = (uint32_t)(sext(d, 8));
        S.pc = S.ea = S.pc + disp * 2 + 2;
    }
}

/*  code                 cycles  t-bit
 *  0000 0000 0010 1000  1       -
 *  CLRMAC
 */
static void CLRMAC(void) {
    S.mach = 0;
    S.macl = 0;
}

/*  code                 cycles  t-bit
 *  0000 0000 0000 1000  1       -
 *  CLRT
 */
static void CLRT(void) {
    S.sr &= ~SH_T;
}

/*  code                 cycles  t-bit
 *  0011 nnnn mmmm 0000  1       comparison result
 *  CMP_EQ  Rm,Rn
 */
static void CMPEQ(uint32_t m, uint32_t n) {
    if (S.r[n] == S.r[m])
        S.sr |= SH_T;
    else
        S.sr &= ~SH_T;
}

/*  code                 cycles  t-bit
 *  0011 nnnn mmmm 0011  1       comparison result
 *  CMP_GE  Rm,Rn
 */
static void CMPGE(uint32_t m, uint32_t n) {
    if ((int32_t)S.r[n] >= (int32_t)S.r[m])
        S.sr |= SH_T;
    else
        S.sr &= ~SH_T;
}

/*  code                 cycles  t-bit
 *  0011 nnnn mmmm 0111  1       comparison result
 *  CMP_GT  Rm,Rn
 */
static void CMPGT(uint32_t m, uint32_t n) {
    if ((int32_t)S.r[n] > (int32_t)S.r[m])
        S.sr |= SH_T;
    else
        S.sr &= ~SH_T;
}

/*  code                 cycles  t-bit
 *  0011 nnnn mmmm 0110  1       comparison result
 *  CMP_HI  Rm,Rn
 */
static void CMPHI(uint32_t m, uint32_t n) {
    if (S.r[n] > S.r[m])
        S.sr |= SH_T;
    else
        S.sr &= ~SH_T;
}

/*  code                 cycles  t-bit
 *  0011 nnnn mmmm 0010  1       comparison result
 *  CMP_HS  Rm,Rn
 */
static void CMPHS(uint32_t m, uint32_t n) {
    if (S.r[n] >= S.r[m])
        S.sr |= SH_T;
    else
        S.sr &= ~SH_T;
}

/*  code                 cycles  t-bit
 *  0100 nnnn 0001 0101  1       comparison result
 *  CMP_PL  Rn
 */
static void CMPPL(uint32_t n) {
    if ((int32_t)S.r[n] > 0)
        S.sr |= SH_T;
    else
        S.sr &= ~SH_T;
}

/*  code                 cycles  t-bit
 *  0100 nnnn 0001 0001  1       comparison result
 *  CMP_PZ  Rn
 */
static void CMPPZ(uint32_t n) {
    if ((int32_t)S.r[n] >= 0)
        S.sr |= SH_T;
    else
        S.sr &= ~SH_T;
}

/*  code                 cycles  t-bit
 *  0010 nnnn mmmm 1100  1       comparison result
 * CMP_STR  Rm,Rn
 */
static void CMPSTR(uint32_t m, uint32_t n) {
    uint32_t temp = S.r[n] ^ S.r[m];
    uint8_t upper_byte = (uint8_t)(temp >> 24);
    uint8_t mid_upper_byte = (uint8_t)(temp >> 16);
    uint8_t mid_lower_byte = (uint8_t)(temp >> 8);
    uint8_t lower_byte = (uint8_t)(temp);
    if (upper_byte && mid_upper_byte && mid_lower_byte && lower_byte)
        S.sr &= ~SH_T;
    else
        S.sr |= SH_T;
}

/*  code                 cycles  t-bit
 *  1000 1000 iiii iiii  1       comparison result
 *  CMP/EQ #imm,R0
 */
static void CMPIM(uint32_t i) {
    uint32_t imm = (uint32_t)sext(i, 8);

    if (S.r[0] == imm)
        S.sr |= SH_T;
    else
        S.sr &= ~SH_T;
}

/*  code                 cycles  t-bit
 *  0010 nnnn mmmm 0111  1       calculation result
 *  DIV0S   Rm,Rn
 */
static void DIV0S(uint32_t m, uint32_t n) {
    if (!bit(S.r[n], 31))
        S.sr &= ~SH_Q;
    else
        S.sr |= SH_Q;

    if (!bit(S.r[m], 31))
        S.sr &= ~SH_M;
    else
        S.sr |= SH_M;

    if (bit(S.r[m] ^ S.r[n], 31))
        S.sr |= SH_T;
    else
        S.sr &= ~SH_T;
}

/*  code                 cycles  t-bit
 *  0000 0000 0001 1001  1       0
 *  DIV0U
 */
static void DIV0U(void) {
    S.sr &= ~(SH_M | SH_Q | SH_T);
}

/*  code                 cycles  t-bit
 *  0011 nnnn mmmm 0100  1       calculation result
 *  DIV1 Rm,Rn
 */
static void DIV1(uint32_t m, uint32_t n) {
    uint32_t old_q = S.sr & SH_Q;
    if (0x80000000 & S.r[n])
        S.sr |= SH_Q;
    else
        S.sr &= ~SH_Q;

    S.r[n] = (S.r[n] << 1) | (S.sr & SH_T);

    if (!old_q) {
        if (!(S.sr & SH_M)) {
            uint32_t tmp = S.r[n];
            S.r[n] -= S.r[m];
            if (!(S.sr & SH_Q))
                if (S.r[n] > tmp)
                    S.sr |= SH_Q;
                else
                    S.sr &= ~SH_Q;
            else
                if (S.r[n] > tmp)
                    S.sr &= ~SH_Q;
                else
                    S.sr |= SH_Q;
        } else {
            uint32_t tmp = S.r[n];
            S.r[n] += S.r[m];
            if (!(S.sr & SH_Q)) {
                if (S.r[n] < tmp)
                    S.sr &= ~SH_Q;
                else
                    S.sr |= SH_Q;
            } else {
                if (S.r[n] < tmp)
                    S.sr |= SH_Q;
                else
                    S.sr &= ~SH_Q;
            }
        }
    } else {
        if (!(S.sr & SH_M)) {
            uint32_t tmp = S.r[n];
            S.r[n] += S.r[m];
            if (!(S.sr & SH_Q))
                if (S.r[n] < tmp)
                    S.sr |= SH_Q;
                else
                    S.sr &= ~SH_Q;
            else
                if (S.r[n] < tmp)
                    S.sr &= ~SH_Q;
                else
                    S.sr |= SH_Q;
        } else {
            uint32_t tmp = S.r[n];
            S.r[n] -= S.r[m];
            if (!(S.sr & SH_Q))
                if (S.r[n] > tmp)
                    S.sr &= ~SH_Q;
                else
                    S.sr |= SH_Q;
            else
                if (S.r[n] > tmp)
                    S.sr |= SH_Q;
                else
                    S.sr &= ~SH_Q;
        }
    }

    uint32_t tmp = (S.sr & (SH_Q | SH_M));
    if (tmp == 0 || tmp == 0x300) /* if Q == M set T else clear T */
        S.sr |= SH_T;
    else
        S.sr &= ~SH_T;
}

/*  EXTS.B  Rm,Rn */
static void EXTSB(uint32_t m, uint32_t n) {
    S.r[n] = (uint32_t)(sext(S.r[m], 8));
}

/*  EXTS.W  Rm,Rn */
static void EXTSW(uint32_t m, uint32_t n) {
    S.r[n] = (uint32_t)(sext(S.r[m], 16));
}

/*  EXTU.B  Rm,Rn */
static void EXTUB(uint32_t m, uint32_t n) {
    S.r[n] = S.r[m] & 0x000000ff;
}

/*  EXTU.W  Rm,Rn */
static void EXTUW(uint32_t m, uint32_t n) {
    S.r[n] = S.r[m] & 0x0000ffff;
}

/*  JMP     @Rm */
static void JMP(uint32_t m) {
    S.delay = S.ea = S.r[m];
}

/*  JSR     @Rm */
static void JSR(uint32_t m) {
    S.pr = S.pc + 2;
    S.delay = S.ea = S.r[m];
}

/*  LDC     Rm,GBR */
static void LDCGBR(uint32_t m) {
    S.gbr = S.r[m];
}

/*  LDC     Rm,VBR */
static void LDCVBR(uint32_t m) {
    S.vbr = S.r[m];
}

/*  LDC.L   @Rm+,GBR */
static void LDCMGBR(uint32_t m) {
    S.ea = S.r[m];
    S.gbr = rd32(S.ea);
    S.r[m] += 4;
}

/*  LDC.L   @Rm+,VBR */
static void LDCMVBR(uint32_t m) {
    S.ea = S.r[m];
    S.vbr = rd32(S.ea);
    S.r[m] += 4;
}

/*  LDS     Rm,MACH */
static void LDSMACH(uint32_t m) {
    S.mach = S.r[m];
}

/*  LDS     Rm,MACL */
static void LDSMACL(uint32_t m) {
    S.macl = S.r[m];
}

/*  LDS     Rm,PR */
static void LDSPR(uint32_t m) {
    S.pr = S.r[m];
}

/*  LDS.L   @Rm+,MACH */
static void LDSMMACH(uint32_t m) {
    S.ea = S.r[m];
    S.mach = rd32(S.ea);
    S.r[m] += 4;
}

/*  LDS.L   @Rm+,MACL */
static void LDSMMACL(uint32_t m) {
    S.ea = S.r[m];
    S.macl = rd32(S.ea);
    S.r[m] += 4;
}

/*  LDS.L   @Rm+,PR */
static void LDSMPR(uint32_t m) {
    S.ea = S.r[m];
    S.pr = rd32(S.ea);
    S.r[m] += 4;
}

/*  MAC.W   @Rm+,@Rn+ */
static void MAC_W(uint32_t m, uint32_t n) {
    int32_t tempn = (int32_t)(int16_t)rd16(S.r[n]);
    S.r[n] += 2;

    int32_t tempm = (int32_t)(int16_t)rd16(S.r[m]);
    S.r[m] += 2;

    uint32_t templ = S.macl;
    tempm *= tempn;

    int32_t dest = (int32_t)(bit(S.macl, 31));
    int32_t src = bit(tempm, 31) + dest;
    tempn = bit(tempm, 31) ? -1 : 0;

    S.macl += (uint32_t)(tempm);

    int32_t ans = (int32_t)(bit(S.macl, 31)) + dest;

    if (S.sr & SH_S) {
        if (ans == 1) {
            if (src == 0)
                S.macl = 0x7fffffff;
            else if (src == 2)
                S.macl = 0x80000000;
        }
    } else {
        S.mach += (uint32_t)(tempn);
        if (templ > S.macl)
            S.mach += 1;
        // The SH-1's MAC is 42 bits, where MAME's SH-2 keeps 64: after this MAC.W, MACH bits 31..10
        // follow bit 9 (Programming Manual 6.30). LDS and LDS.L still store all of MACH, and a
        // saturating MAC.W leaves it, where the SH-1 keeps the low 10 bits sign-extended (6.28) and
        // an overflow sets bit 0 (6.30).
        S.mach = (S.mach & 0x3ff) | ((S.mach & 0x200) ? 0xfffffc00u : 0);
    }
}

/*  MOV     Rm,Rn */
static void MOV(uint32_t m, uint32_t n) {
    S.r[n] = S.r[m];
}

/*  MOV.B   Rm,@Rn */
static void MOVBS(uint32_t m, uint32_t n) {
    S.ea = S.r[n];
    wr8(S.ea, S.r[m] & 0x000000ff);
}

/*  MOV.W   Rm,@Rn */
static void MOVWS(uint32_t m, uint32_t n) {
    S.ea = S.r[n];
    wr16(S.ea, S.r[m] & 0x0000ffff);
}

/*  MOV.L   Rm,@Rn */
static void MOVLS(uint32_t m, uint32_t n) {
    S.ea = S.r[n];
    wr32(S.ea, S.r[m]);
}

/*  MOV.B   @Rm,Rn */
static void MOVBL(uint32_t m, uint32_t n) {
    S.ea = S.r[m];
    S.r[n] = (uint32_t)sext(rd8(S.ea), 8);
}

/*  MOV.W   @Rm,Rn */
static void MOVWL(uint32_t m, uint32_t n) {
    S.ea = S.r[m];
    S.r[n] = (uint32_t)sext(rd16(S.ea), 16);
}

/*  MOV.L   @Rm,Rn */
static void MOVLL(uint32_t m, uint32_t n) {
    S.ea = S.r[m];
    S.r[n] = rd32(S.ea);
}

/*  MOV.B   Rm,@-Rn */
static void MOVBM(uint32_t m, uint32_t n) {
    uint8_t data = (uint8_t)(S.r[m]);

    S.r[n] -= 1;
    wr8(S.r[n], data);
}

/*  MOV.W   Rm,@-Rn */
static void MOVWM(uint32_t m, uint32_t n) {
    uint16_t data = (uint16_t)(S.r[m]);

    S.r[n] -= 2;
    wr16(S.r[n], data);
}

/*  MOV.L   Rm,@-Rn */
static void MOVLM(uint32_t m, uint32_t n) {
    uint32_t data = S.r[m];

    S.r[n] -= 4;
    wr32(S.r[n], data);
}

/*  MOV.B   @Rm+,Rn */
static void MOVBP(uint32_t m, uint32_t n) {
    S.r[n] = (uint32_t)sext(rd8(S.r[m]), 8);
    if (n != m)
        S.r[m] += 1;
}

/*  MOV.W   @Rm+,Rn */
static void MOVWP(uint32_t m, uint32_t n) {
    S.r[n] = (uint32_t)sext(rd16(S.r[m]), 16);
    if (n != m)
        S.r[m] += 2;
}

/*  MOV.L   @Rm+,Rn */
static void MOVLP(uint32_t m, uint32_t n) {
    S.r[n] = rd32(S.r[m]);
    if (n != m)
        S.r[m] += 4;
}

/*  MOV.B   Rm,@(R0,Rn) */
static void MOVBS0(uint32_t m, uint32_t n) {
    S.ea = S.r[n] + S.r[0];
    wr8(S.ea, (uint8_t)S.r[m]);
}

/*  MOV.W   Rm,@(R0,Rn) */
static void MOVWS0(uint32_t m, uint32_t n) {
    S.ea = S.r[n] + S.r[0];
    wr16(S.ea, (uint16_t)S.r[m]);
}

/*  MOV.L   Rm,@(R0,Rn) */
static void MOVLS0(uint32_t m, uint32_t n) {
    S.ea = S.r[n] + S.r[0];
    wr32(S.ea, S.r[m]);
}

/*  MOV.B   @(R0,Rm),Rn */
static void MOVBL0(uint32_t m, uint32_t n) {
    S.ea = S.r[m] + S.r[0];
    S.r[n] = (uint32_t)sext(rd8(S.ea), 8);
}

/*  MOV.W   @(R0,Rm),Rn */
static void MOVWL0(uint32_t m, uint32_t n) {
    S.ea = S.r[m] + S.r[0];
    S.r[n] = (uint32_t)sext(rd16(S.ea), 16);
}

/*  MOV.L   @(R0,Rm),Rn */
static void MOVLL0(uint32_t m, uint32_t n) {
    S.ea = S.r[m] + S.r[0];
    S.r[n] = rd32(S.ea);
}

/*  MOV     #imm,Rn */
static void MOVI(uint32_t i, uint32_t n) {
    S.r[n] = (uint32_t)sext(i, 8);
}

/*  MOV.W   @(disp8,PC),Rn */
static void MOVWI(uint32_t d, uint32_t n) {
    uint32_t disp = d & 0xff;
    S.ea = S.pc + disp * 2 + 2;
    S.r[n] = (uint32_t)sext(rd16(S.ea), 16);
}

/*  MOV.L   @(disp8,PC),Rn */
static void MOVLI(uint32_t d, uint32_t n) {
    uint32_t disp = d & 0xff;
    S.ea = ((S.pc + 2) & ~3u) + disp * 4;
    S.r[n] = rd32(S.ea);
}

/*  MOV.B   @(disp8,GBR),R0 */
static void MOVBLG(uint32_t d) {
    uint32_t disp = d & 0xff;
    S.ea = S.gbr + disp;
    S.r[0] = (uint32_t)sext(rd8(S.ea), 8);
}

/*  MOV.W   @(disp8,GBR),R0 */
static void MOVWLG(uint32_t d) {
    uint32_t disp = d & 0xff;
    S.ea = S.gbr + disp * 2;
    S.r[0] = (uint32_t)sext(rd16(S.ea), 16);
}

/*  MOV.L   @(disp8,GBR),R0 */
static void MOVLLG(uint32_t d) {
    uint32_t disp = d & 0xff;
    S.ea = S.gbr + disp * 4;
    S.r[0] = rd32(S.ea);
}

/*  MOV.B   R0,@(disp8,GBR) */
static void MOVBSG(uint32_t d) {
    uint32_t disp = d & 0xff;
    S.ea = S.gbr + disp;
    wr8(S.ea, (uint8_t)S.r[0]);
}

/*  MOV.W   R0,@(disp8,GBR) */
static void MOVWSG(uint32_t d) {
    uint32_t disp = d & 0xff;
    S.ea = S.gbr + disp * 2;
    wr16(S.ea, (uint16_t)S.r[0]);
}

/*  MOV.L   R0,@(disp8,GBR) */
static void MOVLSG(uint32_t d) {
    uint32_t disp = d & 0xff;
    S.ea = S.gbr + disp * 4;
    wr32(S.ea, S.r[0]);
}

/*  MOV.B   R0,@(disp4,Rn) */
static void MOVBS4(uint32_t d, uint32_t n) {
    uint32_t disp = d & 0x0f;
    S.ea = S.r[n] + disp;
    wr8(S.ea, (uint8_t)S.r[0]);
}

/*  MOV.W   R0,@(disp4,Rn) */
static void MOVWS4(uint32_t d, uint32_t n) {
    uint32_t disp = d & 0x0f;
    S.ea = S.r[n] + disp * 2;
    wr16(S.ea, (uint16_t)S.r[0]);
}

/* MOV.L Rm,@(disp4,Rn) */
static void MOVLS4(uint32_t m, uint32_t d, uint32_t n) {
    uint32_t disp = d & 0x0f;
    S.ea = S.r[n] + disp * 4;
    wr32(S.ea, S.r[m]);
}

/*  MOV.B   @(disp4,Rm),R0 */
static void MOVBL4(uint32_t m, uint32_t d) {
    uint32_t disp = d & 0x0f;
    S.ea = S.r[m] + disp;
    S.r[0] = (uint32_t)sext(rd8(S.ea), 8);
}

/*  MOV.W   @(disp4,Rm),R0 */
static void MOVWL4(uint32_t m, uint32_t d) {
    uint32_t disp = d & 0x0f;
    S.ea = S.r[m] + disp * 2;
    S.r[0] = (uint32_t)sext(rd16(S.ea), 16);
}

/*  MOV.L   @(disp4,Rm),Rn */
static void MOVLL4(uint32_t m, uint32_t d, uint32_t n) {
    uint32_t disp = d & 0x0f;
    S.ea = S.r[m] + disp * 4;
    S.r[n] = rd32(S.ea);
}

/*  MOVA    @(disp8,PC),R0 */
static void MOVA(uint32_t d) {
    uint32_t disp = d & 0xff;
    S.ea = ((S.pc + 2) & ~3u) + disp * 4;
    S.r[0] = S.ea;
}

/*  MOVT    Rn */
static void MOVT(uint32_t n) {
    S.r[n] = S.sr & SH_T;
}

/*  MULS    Rm,Rn */
static void MULS(uint32_t m, uint32_t n) {
    S.macl = (uint32_t)((int16_t)S.r[n] * (int16_t)S.r[m]);
}

/*  MULU    Rm,Rn */
static void MULU(uint32_t m, uint32_t n) {
    S.macl = (S.r[n] & 0xffff) * (S.r[m] & 0xffff);
}

/*  NEG     Rm,Rn */
static void NEG(uint32_t m, uint32_t n) {
    S.r[n] = 0 - S.r[m];
}

/*  NEGC    Rm,Rn */
static void NEGC(uint32_t m, uint32_t n) {
    uint32_t temp = S.r[m];
    S.r[n] = -temp - (S.sr & SH_T);
    if (temp || (S.sr & SH_T))
        S.sr |= SH_T;
    else
        S.sr &= ~SH_T;
}

/*  NOP */
static void NOP(void) {
}

/*  NOT     Rm,Rn */
static void NOT(uint32_t m, uint32_t n) {
    S.r[n] = ~S.r[m];
}

/*  OR      Rm,Rn */
static void OR(uint32_t m, uint32_t n) {
    S.r[n] |= S.r[m];
}

/*  OR      #imm,R0 */
static void ORI(uint32_t i) {
    S.r[0] |= i;
}

/*  OR.B    #imm,@(R0,GBR) */
static void ORM(uint32_t i) {
    S.ea = S.gbr + S.r[0];
    wr8(S.ea, rd8(S.ea) | (uint8_t)i);
}

/*  ROTCL   Rn */
static void ROTCL(uint32_t n) {
    uint32_t temp = (S.r[n] >> 31) & SH_T;
    S.r[n] = (S.r[n] << 1) | (S.sr & SH_T);
    S.sr = (S.sr & ~SH_T) | temp;
}

/*  ROTCR   Rn */
static void ROTCR(uint32_t n) {
    uint32_t temp = (S.sr & SH_T) << 31;
    if (S.r[n] & SH_T)
        S.sr |= SH_T;
    else
        S.sr &= ~SH_T;
    S.r[n] = (S.r[n] >> 1) | temp;
}

/*  ROTL    Rn */
static void ROTL(uint32_t n) {
    S.sr = (S.sr & ~SH_T) | ((S.r[n] >> 31) & SH_T);
    S.r[n] = rotl1(S.r[n], 1);
}

/*  ROTR    Rn */
static void ROTR(uint32_t n) {
    S.sr = (S.sr & ~SH_T) | (S.r[n] & SH_T);
    S.r[n] = rotr1(S.r[n], 1);
}

/*  RTS */
static void RTS(void) {
    S.delay = S.ea = S.pr;
}

/*  SETT */
static void SETT(void) {
    S.sr |= SH_T;
}

/*  SHAL    Rn      (same as SHLL) */
static void SHAL(uint32_t n) {
    S.sr = (S.sr & ~SH_T) | ((S.r[n] >> 31) & SH_T);
    S.r[n] <<= 1;
}

/*  SHAR    Rn */
static void SHAR(uint32_t n) {
    S.sr = (S.sr & ~SH_T) | (S.r[n] & SH_T);
    S.r[n] = (uint32_t)((int32_t)S.r[n] >> 1);
}

/*  SHLL    Rn      (same as SHAL) */
static void SHLL(uint32_t n) {
    S.sr = (S.sr & ~SH_T) | ((S.r[n] >> 31) & SH_T);
    S.r[n] <<= 1;
}

/*  SHLL2   Rn */
static void SHLL2(uint32_t n) {
    S.r[n] <<= 2;
}

/*  SHLL8   Rn */
static void SHLL8(uint32_t n) {
    S.r[n] <<= 8;
}

/*  SHLL16  Rn */
static void SHLL16(uint32_t n) {
    S.r[n] <<= 16;
}

/*  SHLR    Rn */
static void SHLR(uint32_t n) {
    S.sr = (S.sr & ~SH_T) | (S.r[n] & SH_T);
    S.r[n] >>= 1;
}

/*  SHLR2   Rn */
static void SHLR2(uint32_t n) {
    S.r[n] >>= 2;
}

/*  SHLR8   Rn */
static void SHLR8(uint32_t n) {
    S.r[n] >>= 8;
}

/*  SHLR16  Rn */
static void SHLR16(uint32_t n) {
    S.r[n] >>= 16;
}

/*  STC     SR,Rn */
static void STCSR(uint32_t n) {
    S.r[n] = S.sr;
}

/*  STC     GBR,Rn */
static void STCGBR(uint32_t n) {
    S.r[n] = S.gbr;
}

/*  STC     VBR,Rn */
static void STCVBR(uint32_t n) {
    S.r[n] = S.vbr;
}

/*  STC.L   SR,@-Rn */
static void STCMSR(uint32_t n) {
    S.r[n] -= 4;
    S.ea = S.r[n];
    wr32(S.ea, S.sr);
}

/*  STC.L   GBR,@-Rn */
static void STCMGBR(uint32_t n) {
    S.r[n] -= 4;
    S.ea = S.r[n];
    wr32(S.ea, S.gbr);
}

/*  STC.L   VBR,@-Rn */
static void STCMVBR(uint32_t n) {
    S.r[n] -= 4;
    S.ea = S.r[n];
    wr32(S.ea, S.vbr);
}

/*  STS     MACH,Rn */
static void STSMACH(uint32_t n) {
    S.r[n] = S.mach;
}

/*  STS     MACL,Rn */
static void STSMACL(uint32_t n) {
    S.r[n] = S.macl;
}

/*  STS     PR,Rn */
static void STSPR(uint32_t n) {
    S.r[n] = S.pr;
}

/*  STS.L   MACH,@-Rn */
static void STSMMACH(uint32_t n) {
    S.r[n] -= 4;
    S.ea = S.r[n];
    wr32(S.ea, S.mach);
}

/*  STS.L   MACL,@-Rn */
static void STSMMACL(uint32_t n) {
    S.r[n] -= 4;
    S.ea = S.r[n];
    wr32(S.ea, S.macl);
}

/*  STS.L   PR,@-Rn */
static void STSMPR(uint32_t n) {
    S.r[n] -= 4;
    S.ea = S.r[n];
    wr32(S.ea, S.pr);
}

/*  SUB     Rm,Rn */
static void SUB(uint32_t m, uint32_t n) {
    S.r[n] -= S.r[m];
}

/*  SUBC    Rm,Rn */
static void SUBC(uint32_t m, uint32_t n) {
    uint32_t tmp1 = S.r[n] - S.r[m];
    uint32_t tmp0 = S.r[n];
    S.r[n] = tmp1 - (S.sr & SH_T);
    if (tmp0 < tmp1)
        S.sr |= SH_T;
    else
        S.sr &= ~SH_T;
    if (tmp1 < S.r[n])
        S.sr |= SH_T;
}

/*  SUBV    Rm,Rn */
static void SUBV(uint32_t m, uint32_t n) {
    int32_t dest = (int32_t)(bit(S.r[n], 31));
    int32_t src = (int32_t)(bit(S.r[m], 31));
    src += dest;

    S.r[n] -= S.r[m];

    int32_t ans = (int32_t)(bit(S.r[n], 31));
    ans += dest;

    if (src == 1 && ans == 1)
        S.sr |= SH_T;
    else
        S.sr &= ~SH_T;
}

/*  SWAP.B  Rm,Rn */
static void SWAPB(uint32_t m, uint32_t n) {
    uint32_t temp = S.r[m] & 0xffff0000;
    temp |= (S.r[m] & 0x000000ff) << 8;
    S.r[n] = (uint8_t)(S.r[m] >> 8);
    S.r[n] = S.r[n] | temp;
}

/*  SWAP.W  Rm,Rn */
static void SWAPW(uint32_t m, uint32_t n) {
    uint32_t temp = S.r[m] >> 16;
    S.r[n] = (S.r[m] << 16) | temp;
}

/*  TAS.B   @Rn */
static void TAS(uint32_t n) {
    S.ea = S.r[n];

    /* Bus Lock enable */
    uint32_t temp = rd8(S.ea);
    if (temp == 0)
        S.sr |= SH_T;
    else
        S.sr &= ~SH_T;
    temp |= 0x80;
    /* Bus Lock disable */
    wr8(S.ea, (uint8_t)(temp));
}

/*  TST     Rm,Rn */
static void TST(uint32_t m, uint32_t n) {
    if ((S.r[n] & S.r[m]) == 0)
        S.sr |= SH_T;
    else
        S.sr &= ~SH_T;
}

/*  TST     #imm,R0 */
static void TSTI(uint32_t i) {
    uint32_t imm = i & 0xff;

    if ((imm & S.r[0]) == 0)
        S.sr |= SH_T;
    else
        S.sr &= ~SH_T;
}

/*  TST.B   #imm,@(R0,GBR) */
static void TSTM(uint32_t i) {
    uint32_t imm = i & 0xff;

    S.ea = S.gbr + S.r[0];
    if ((imm & rd8(S.ea)) == 0)
        S.sr |= SH_T;
    else
        S.sr &= ~SH_T;
}

/*  XOR     Rm,Rn */
static void XOR(uint32_t m, uint32_t n) {
    S.r[n] ^= S.r[m];
}

/*  XOR     #imm,R0 */
static void XORI(uint32_t i) {
    S.r[0] ^= i & 0x000000ff;
}

/*  XOR.B   #imm,@(R0,GBR) */
static void XORM(uint32_t i) {
    S.ea = S.gbr + S.r[0];
    wr8(S.ea, rd8(S.ea) ^ (uint8_t)i);
}

/*  XTRCT   Rm,Rn */
static void XTRCT(uint32_t m, uint32_t n) {
    S.r[n] = (S.r[n] >> 16) | (S.r[m] << 16);
}

/*  SLEEP */
static void SLEEP(void) {
    if (S.sleep != SLEEP_WOKEN)
        S.pc -= 2;
    /* Wait_for_exception; */
    if (S.sleep == SLEEP_AWAKE)
        S.sleep = SLEEP_WAITING;
    else if (S.sleep == SLEEP_WOKEN)
        S.sleep = SLEEP_AWAKE;
}

/* Common dispatch. The boundary hook refuses undefined code, so every code here is an instruction. */

static void op0010(uint16_t opcode) {
    switch (opcode & 15) {
    case  0: MOVBS(reg_m(opcode), reg_n(opcode)); break;
    case  1: MOVWS(reg_m(opcode), reg_n(opcode)); break;
    case  2: MOVLS(reg_m(opcode), reg_n(opcode)); break;
    case  4: MOVBM(reg_m(opcode), reg_n(opcode)); break;
    case  5: MOVWM(reg_m(opcode), reg_n(opcode)); break;
    case  6: MOVLM(reg_m(opcode), reg_n(opcode)); break;
    case  7: DIV0S(reg_m(opcode), reg_n(opcode)); break;
    case  8: TST(reg_m(opcode), reg_n(opcode)); break;
    case  9: AND(reg_m(opcode), reg_n(opcode)); break;
    case 10: XOR(reg_m(opcode), reg_n(opcode)); break;
    case 11: OR(reg_m(opcode), reg_n(opcode)); break;
    case 12: CMPSTR(reg_m(opcode), reg_n(opcode)); break;
    case 13: XTRCT(reg_m(opcode), reg_n(opcode)); break;
    case 14: MULU(reg_m(opcode), reg_n(opcode)); break;
    case 15: MULS(reg_m(opcode), reg_n(opcode)); break;
    }
}

static void op0011(uint16_t opcode) {
    switch (opcode & 15) {
    case  0: CMPEQ(reg_m(opcode), reg_n(opcode)); break;
    case  2: CMPHS(reg_m(opcode), reg_n(opcode)); break;
    case  3: CMPGE(reg_m(opcode), reg_n(opcode)); break;
    case  4: DIV1(reg_m(opcode), reg_n(opcode)); break;
    case  6: CMPHI(reg_m(opcode), reg_n(opcode)); break;
    case  7: CMPGT(reg_m(opcode), reg_n(opcode)); break;
    case  8: SUB(reg_m(opcode), reg_n(opcode)); break;
    case 10: SUBC(reg_m(opcode), reg_n(opcode)); break;
    case 11: SUBV(reg_m(opcode), reg_n(opcode)); break;
    case 12: ADD(reg_m(opcode), reg_n(opcode)); break;
    case 14: ADDC(reg_m(opcode), reg_n(opcode)); break;
    case 15: ADDV(reg_m(opcode), reg_n(opcode)); break;
    }
}

static void op0110(uint16_t opcode) {
    switch (opcode & 15) {
    case  0: MOVBL(reg_m(opcode), reg_n(opcode)); break;
    case  1: MOVWL(reg_m(opcode), reg_n(opcode)); break;
    case  2: MOVLL(reg_m(opcode), reg_n(opcode)); break;
    case  3: MOV(reg_m(opcode), reg_n(opcode)); break;
    case  4: MOVBP(reg_m(opcode), reg_n(opcode)); break;
    case  5: MOVWP(reg_m(opcode), reg_n(opcode)); break;
    case  6: MOVLP(reg_m(opcode), reg_n(opcode)); break;
    case  7: NOT(reg_m(opcode), reg_n(opcode)); break;
    case  8: SWAPB(reg_m(opcode), reg_n(opcode)); break;
    case  9: SWAPW(reg_m(opcode), reg_n(opcode)); break;
    case 10: NEGC(reg_m(opcode), reg_n(opcode)); break;
    case 11: NEG(reg_m(opcode), reg_n(opcode)); break;
    case 12: EXTUB(reg_m(opcode), reg_n(opcode)); break;
    case 13: EXTUW(reg_m(opcode), reg_n(opcode)); break;
    case 14: EXTSB(reg_m(opcode), reg_n(opcode)); break;
    case 15: EXTSW(reg_m(opcode), reg_n(opcode)); break;
    }
}

static void op1000(uint16_t opcode) {
    switch ((opcode >> 8) & 15) {
    case  0: MOVBS4(opcode & 0x0fu, reg_m(opcode)); break;
    case  1: MOVWS4(opcode & 0x0fu, reg_m(opcode)); break;
    case  4: MOVBL4(reg_m(opcode), opcode & 0x0fu); break;
    case  5: MOVWL4(reg_m(opcode), opcode & 0x0fu); break;
    case  8: CMPIM(opcode & 0xffu); break;
    case  9: BT(opcode & 0xffu); break;
    case 11: BF(opcode & 0xffu); break;
    }
}

static void op1100(uint16_t opcode) {
    switch ((opcode >> 8) & 15) {
    case  0: MOVBSG(opcode & 0xffu); break;
    case  1: MOVWSG(opcode & 0xffu); break;
    case  2: MOVLSG(opcode & 0xffu); break;
    case  3: TRAPA(opcode & 0xffu); break;
    case  4: MOVBLG(opcode & 0xffu); break;
    case  5: MOVWLG(opcode & 0xffu); break;
    case  6: MOVLLG(opcode & 0xffu); break;
    case  7: MOVA(opcode & 0xffu); break;
    case  8: TSTI(opcode & 0xffu); break;
    case  9: ANDI(opcode & 0xffu); break;
    case 10: XORI(opcode & 0xffu); break;
    case 11: ORI(opcode & 0xffu); break;
    case 12: TSTM(opcode & 0xffu); break;
    case 13: ANDM(opcode & 0xffu); break;
    case 14: XORM(opcode & 0xffu); break;
    case 15: ORM(opcode & 0xffu); break;
    }
}

static void execute_one_0000(uint16_t opcode) {
    // 04,05,06,07 always the same, 0c,0d,0e,0f always the same, other change based on upper bits

    switch (opcode & 0x3fu) {
    case 0x02: STCSR(reg_n(opcode)); break;
    case 0x04: MOVBS0(reg_m(opcode), reg_n(opcode)); break;
    case 0x05: MOVWS0(reg_m(opcode), reg_n(opcode)); break;
    case 0x06: MOVLS0(reg_m(opcode), reg_n(opcode)); break;
    case 0x08: CLRT(); break;
    case 0x09: NOP(); break;
    case 0x0a: STSMACH(reg_n(opcode)); break;
    case 0x0b: RTS(); break;
    case 0x0c: MOVBL0(reg_m(opcode), reg_n(opcode)); break;
    case 0x0d: MOVWL0(reg_m(opcode), reg_n(opcode)); break;
    case 0x0e: MOVLL0(reg_m(opcode), reg_n(opcode)); break;

    case 0x12: STCGBR(reg_n(opcode)); break;
    case 0x14: MOVBS0(reg_m(opcode), reg_n(opcode)); break;
    case 0x15: MOVWS0(reg_m(opcode), reg_n(opcode)); break;
    case 0x16: MOVLS0(reg_m(opcode), reg_n(opcode)); break;
    case 0x18: SETT(); break;
    case 0x19: DIV0U(); break;
    case 0x1a: STSMACL(reg_n(opcode)); break;
    case 0x1b: SLEEP(); break;
    case 0x1c: MOVBL0(reg_m(opcode), reg_n(opcode)); break;
    case 0x1d: MOVWL0(reg_m(opcode), reg_n(opcode)); break;
    case 0x1e: MOVLL0(reg_m(opcode), reg_n(opcode)); break;

    case 0x22: STCVBR(reg_n(opcode)); break;
    case 0x24: MOVBS0(reg_m(opcode), reg_n(opcode)); break;
    case 0x25: MOVWS0(reg_m(opcode), reg_n(opcode)); break;
    case 0x26: MOVLS0(reg_m(opcode), reg_n(opcode)); break;
    case 0x28: CLRMAC(); break;
    case 0x29: MOVT(reg_n(opcode)); break;
    case 0x2a: STSPR(reg_n(opcode)); break;
    case 0x2b: RTE(); break;
    case 0x2c: MOVBL0(reg_m(opcode), reg_n(opcode)); break;
    case 0x2d: MOVWL0(reg_m(opcode), reg_n(opcode)); break;
    case 0x2e: MOVLL0(reg_m(opcode), reg_n(opcode)); break;

    case 0x34: MOVBS0(reg_m(opcode), reg_n(opcode)); break;
    case 0x35: MOVWS0(reg_m(opcode), reg_n(opcode)); break;
    case 0x36: MOVLS0(reg_m(opcode), reg_n(opcode)); break;
    case 0x3c: MOVBL0(reg_m(opcode), reg_n(opcode)); break;
    case 0x3d: MOVWL0(reg_m(opcode), reg_n(opcode)); break;
    case 0x3e: MOVLL0(reg_m(opcode), reg_n(opcode)); break;
    }
}

static void execute_one_4000(uint16_t opcode) {
    // 0f always the same, others differ

    switch (opcode & 0x3fu) {
    case 0x00: SHLL(reg_n(opcode)); break;
    case 0x01: SHLR(reg_n(opcode)); break;
    case 0x02: STSMMACH(reg_n(opcode)); break;
    case 0x03: STCMSR(reg_n(opcode)); break;
    case 0x04: ROTL(reg_n(opcode)); break;
    case 0x05: ROTR(reg_n(opcode)); break;
    case 0x06: LDSMMACH(reg_n(opcode)); break;
    case 0x07: LDCMSR(opcode); break;
    case 0x08: SHLL2(reg_n(opcode)); break;
    case 0x09: SHLR2(reg_n(opcode)); break;
    case 0x0a: LDSMACH(reg_n(opcode)); break;
    case 0x0b: JSR(reg_n(opcode)); break;
    case 0x0e: LDCSR(opcode); break;
    case 0x0f: MAC_W(reg_m(opcode), reg_n(opcode)); break;

    case 0x11: CMPPZ(reg_n(opcode)); break;
    case 0x12: STSMMACL(reg_n(opcode)); break;
    case 0x13: STCMGBR(reg_n(opcode)); break;
    case 0x15: CMPPL(reg_n(opcode)); break;
    case 0x16: LDSMMACL(reg_n(opcode)); break;
    case 0x17: LDCMGBR(reg_n(opcode)); break;
    case 0x18: SHLL8(reg_n(opcode)); break;
    case 0x19: SHLR8(reg_n(opcode)); break;
    case 0x1a: LDSMACL(reg_n(opcode)); break;
    case 0x1b: TAS(reg_n(opcode)); break;
    case 0x1e: LDCGBR(reg_n(opcode)); break;
    case 0x1f: MAC_W(reg_m(opcode), reg_n(opcode)); break;

    case 0x20: SHAL(reg_n(opcode)); break;
    case 0x21: SHAR(reg_n(opcode)); break;
    case 0x22: STSMPR(reg_n(opcode)); break;
    case 0x23: STCMVBR(reg_n(opcode)); break;
    case 0x24: ROTCL(reg_n(opcode)); break;
    case 0x25: ROTCR(reg_n(opcode)); break;
    case 0x26: LDSMPR(reg_n(opcode)); break;
    case 0x27: LDCMVBR(reg_n(opcode)); break;
    case 0x28: SHLL16(reg_n(opcode)); break;
    case 0x29: SHLR16(reg_n(opcode)); break;
    case 0x2a: LDSPR(reg_n(opcode)); break;
    case 0x2b: JMP(reg_n(opcode)); break;
    case 0x2e: LDCVBR(reg_n(opcode)); break;
    case 0x2f: MAC_W(reg_m(opcode), reg_n(opcode)); break;

    case 0x3f: MAC_W(reg_m(opcode), reg_n(opcode)); break;
    }
}

static void execute_one(uint16_t opcode) {
    switch ((opcode >> 12) & 15) {
    case  0: execute_one_0000(opcode); break;
    case  1: MOVLS4(reg_m(opcode), opcode & 0xfu, reg_n(opcode)); break;
    case  2: op0010(opcode); break;
    case  3: op0011(opcode); break;
    case  4: execute_one_4000(opcode); break;
    case  5: MOVLL4(reg_m(opcode), opcode & 0x0fu, reg_n(opcode)); break;
    case  6: op0110(opcode); break;
    case  7: ADDI(opcode & 0xffu, reg_n(opcode)); break;
    case  8: op1000(opcode); break;
    case  9: MOVWI(opcode & 0xffu, reg_n(opcode)); break;
    case 10: BRA(opcode & 0xfffu); break;
    case 11: BSR(opcode & 0xfffu); break;
    case 12: op1100(opcode); break;
    case 13: MOVLI(opcode & 0xffu, reg_n(opcode)); break;
    case 14: MOVI(opcode & 0xffu, reg_n(opcode)); break;
    }
}

/*  LDC.L   @Rm+,SR */
static void LDCMSR(uint16_t opcode) {
    const uint32_t rn = reg_n(opcode);
    S.ea = S.r[rn];
    S.sr = rd32(S.ea) & SH_FLAGS;
    S.r[rn] += 4;
    test_irq = true;
}

/*  LDC     Rm,SR */
static void LDCSR(uint16_t opcode) {
    S.sr = S.r[reg_n(opcode)] & SH_FLAGS;
    test_irq = true;
}

/*  RTE */
static void RTE(void) {
    S.ea = S.r[15];
    S.delay = rd32(S.ea);
    S.r[15] += 4;
    S.ea = S.r[15];
    S.sr = rd32(S.ea) & SH_FLAGS;
    S.r[15] += 4;
    test_irq = true;
}

/*  TRAPA   #imm */
static void TRAPA(uint32_t i) {
    uint32_t imm = i & 0xff;
    cdbl_exception_entered(imm);

    S.ea = S.vbr + imm * 4;

    S.r[15] -= 4;
    wr32(S.r[15], S.sr);
    S.r[15] -= 4;
    wr32(S.r[15], S.pc);

    S.pc = rd32(S.ea);
}


/* One bit per code, set for undefined code: everything but the SH-1's instructions (Programming
 * Manual Table A.50, less the nine SH-2 instructions of its Table 3). Each list holds instructions
 * with the same bits free for their operands, those bits clear. */
static uint64_t undefined_codes[1024];

static void define(uint16_t fixed, const uint16_t *instructions, unsigned count) {
    const uint16_t operands = (uint16_t)~fixed;
    for (unsigned i = 0; i < count; ++i) {
        /* Every value of the operand bits, counting through those bits alone. */
        uint16_t value = 0;
        do {
            const uint16_t code = (uint16_t)(instructions[i] | value);
            undefined_codes[code >> 6] &= ~((uint64_t)1 << (code & 63));
            value = (uint16_t)((value - operands) & operands);
        } while (value != 0);
    }
}

#define DEFINE(fixed, ...) do { static const uint16_t list[] = {__VA_ARGS__}; \
    define(fixed, list, sizeof list / sizeof list[0]); } while (0)

static void define_codes(void) {
    for (unsigned i = 0; i < 1024; ++i)
        undefined_codes[i] = ~(uint64_t)0;
    /* CLRT, NOP, RTS, SETT, DIV0U, SLEEP, CLRMAC and RTE. */
    DEFINE(0xffff, 0x0008, 0x0009, 0x000b, 0x0018, 0x0019, 0x001b, 0x0028, 0x002b);
    /* One register: STC, STS and MOVT, then the shifts, rotates, CMP/PZ, CMP/PL, STS.L, STC.L,
     * LDS, LDS.L, LDC, LDC.L, JSR, JMP and TAS.B. */
    DEFINE(0xf0ff, 0x0002, 0x0012, 0x0022, 0x000a, 0x001a, 0x002a, 0x0029);
    DEFINE(0xf0ff, 0x4000, 0x4001, 0x4002, 0x4003, 0x4004, 0x4005, 0x4006, 0x4007, 0x4008, 0x4009, 0x400a,
           0x400b, 0x400e, 0x4011, 0x4012, 0x4013, 0x4015, 0x4016, 0x4017, 0x4018, 0x4019, 0x401a, 0x401b,
           0x401e, 0x4020, 0x4021, 0x4022, 0x4023, 0x4024, 0x4025, 0x4026, 0x4027, 0x4028, 0x4029, 0x402a,
           0x402b, 0x402e);
    /* Two registers: MOV through (R0,Rn) and MAC.W, then the 2, 3 and 6 groups. */
    DEFINE(0xf00f, 0x0004, 0x0005, 0x0006, 0x000c, 0x000d, 0x000e, 0x400f);
    DEFINE(0xf00f, 0x2000, 0x2001, 0x2002, 0x2004, 0x2005, 0x2006, 0x2007, 0x2008, 0x2009, 0x200a, 0x200b,
           0x200c, 0x200d, 0x200e, 0x200f);
    DEFINE(0xf00f, 0x3000, 0x3002, 0x3003, 0x3004, 0x3006, 0x3007, 0x3008, 0x300a, 0x300b, 0x300c, 0x300e,
           0x300f);
    DEFINE(0xf00f, 0x6000, 0x6001, 0x6002, 0x6003, 0x6004, 0x6005, 0x6006, 0x6007, 0x6008, 0x6009, 0x600a,
           0x600b, 0x600c, 0x600d, 0x600e, 0x600f);
    /* An 8-bit operand: the 8 and C groups. */
    DEFINE(0xff00, 0x8000, 0x8100, 0x8400, 0x8500, 0x8800, 0x8900, 0x8b00);
    DEFINE(0xff00, 0xc000, 0xc100, 0xc200, 0xc300, 0xc400, 0xc500, 0xc600, 0xc700, 0xc800, 0xc900, 0xca00,
           0xcb00, 0xcc00, 0xcd00, 0xce00, 0xcf00);
    /* The groups one instruction fills. */
    DEFINE(0xf000, 0x1000, 0x5000, 0x7000, 0x9000, 0xa000, 0xb000, 0xd000, 0xe000);
}

static inline bool undefined(uint16_t op) {
    return undefined_codes[op >> 6] >> (op & 63) & 1;
}

/* Instructions that rewrite PC, illegal in a delay slot (section 4.5.3): JMP, JSR, BRA, BSR, RTS,
 * RTE, BT, BF and TRAPA. */
static bool changes_pc(uint16_t op) {
    switch (op & 0xf0ff) {
    case 0x402b: case 0x400b: return true;
    }
    if (op == 0x000b || op == 0x002b) return true;
    switch (op & 0xf000) {
    case 0xa000: case 0xb000: return true;
    }
    switch (op & 0xff00) {
    case 0x8900: case 0x8b00: case 0xc300: return true;
    }
    return false;
}

/* LDC, LDC.L, STC, STC.L, LDS, LDS.L, STS and STS.L (Table 4.9). */
static bool holds_interrupt(uint16_t op) {
    switch (op & 0xf0ff) {
    case 0x400e: case 0x401e: case 0x402e: case 0x4007: case 0x4017: case 0x4027:
    case 0x0002: case 0x0012: case 0x0022: case 0x4003: case 0x4013: case 0x4023:
    case 0x400a: case 0x401a: case 0x402a: case 0x4006: case 0x4016: case 0x4026:
    case 0x000a: case 0x001a: case 0x002a: case 0x4002: case 0x4012: case 0x4022:
        return true;
    }
    return false;
}

void cdbl_cpu_reset(void) {
    memset(&S, 0, sizeof S);
    S.pc = rd32(0);
    S.r[15] = rd32(4);
    S.sr = SH_I;
}

static void enter_exception(unsigned vector, uint32_t pushed_pc, bool woke, const uint32_t *illegal_at) {
    cdbl_exception_entered(vector);
    cdbl_entry_started(illegal_at != NULL, illegal_at ? *illegal_at : pushed_pc, woke);
    S.r[15] -= 4;
    wr32(S.r[15], S.sr);
    S.r[15] -= 4;
    wr32(S.r[15], pushed_pc);
    S.pc = rd32(S.vbr + 4 * vector);
    cdbl_entry_completed();
}

static bool take_address_error(void) {
    const unsigned vector = cdbl_address_error(S.pc);
    if (!vector)
        return false;
    /* SR.I stays as it is (section 4.1.2). A DMA address error ends SLEEP as an interrupt does
     * (section 19.3.2). */
    const bool woke = S.sleep == SLEEP_WAITING;
    if (woke)
        S.sleep = SLEEP_WOKEN;
    S.holding = false;
    enter_exception(vector, S.pc, woke, NULL);
    return true;
}

static bool accept_interrupt(void) {
    /* An address error comes before an interrupt at the same boundary (Figure 4.1), which is then
     * taken at the handler's first instruction. */
    const bool error = take_address_error();
    unsigned vector = 0;
    const unsigned level = cdbl_interrupt_request(&vector);
    if (level == 0 || level <= ((S.sr & SH_I) >> 4))
        return error;
    const bool woke = S.sleep == SLEEP_WAITING;
    if (woke)
        S.sleep = SLEEP_WOKEN;
    cdbl_entry_started(false, S.pc, woke);
    S.r[15] -= 4;
    wr32(S.r[15], S.sr);
    S.r[15] -= 4;
    wr32(S.r[15], S.pc);
    S.sr = (S.sr & ~(uint32_t)SH_I) | (level << 4);
    S.pc = rd32(S.vbr + 4 * vector);
    cdbl_interrupt_accepted(vector);
    cdbl_entry_completed();
    return true;
}

static bool check_interrupts(void) {
    if (S.holding) {
        S.recheck = true;
        return false;
    }
    return accept_interrupt();
}

enum { BOUNDARY_EXECUTE, BOUNDARY_REDIRECT, BOUNDARY_STOP };

static int before_instruction(uint32_t pc, uint16_t *opcode) {
    if (S.recheck) {
        S.recheck = false;
        test_irq = true;
    }
    if (cdbl_boundary())
        return BOUNDARY_STOP;
    const bool slot = S.delay != 0;
    /* An address error is taken at the first boundary outside a delay slot, after the instruction
     * that raised it, interrupt-disabling ones included (sections 4.3.2 and 4.6). */
    if (!slot && take_address_error())
        return BOUNDARY_REDIRECT;
    const bool broke = cdbl_fetch_break(pc);
    const uint16_t op = cdbl_fetch(pc);
    /* A break on this fetch comes before the instruction executes, where the boundary accepts an
     * interrupt. Elsewhere the instruction runs first (section 6.3.3). */
    if (broke && !slot && !S.holding && accept_interrupt())
        return BOUNDARY_REDIRECT;
    if (undefined(op) || (slot && changes_pc(op))) {
        /* General illegal pushes the instruction's address, slot illegal the branch target
         * (sections 4.5.3 and 4.5.4). The instruction does not execute. */
        const uint32_t pushed = slot ? S.delay : pc;
        S.delay = 0;
        S.holding = false;
        enter_exception(slot ? 6 : 4, pushed, false, &pc);
        return BOUNDARY_REDIRECT;
    }
    cdbl_executing(pc, op, slot);
    S.holding = holds_interrupt(op);
    *opcode = op;
    return BOUNDARY_EXECUTE;
}

void cdbl_cpu_run(void) {
    for (;;) {
        if (!S.delay && !S.holding)
            accept_interrupt();
        for (;;) {
            uint16_t opcode = 0;
            const int boundary = before_instruction(S.pc, &opcode);
            if (boundary == BOUNDARY_STOP)
                return;
            if (boundary == BOUNDARY_REDIRECT)
                break;
            if (S.delay) {
                /* The slot runs with PC at the branch destination, so its PC-relative operands take
                 * the destination + 2 (Programming Manual 6.33 and 6.36). */
                S.pc = S.delay;
                S.delay = 0;
            } else {
                S.pc += 2;
            }
            const uint32_t next = S.pc;
            execute_one(opcode);
            cdbl_completed(S.pc != next);
            if (test_irq && !S.delay) {
                /* Cleared first: a request the interrupt controller is still deciding on asks for
                 * the check again. An entry's end is a boundary as well. */
                test_irq = false;
                if (check_interrupts())
                    break;
            }
        }
    }
}

/* The pipeline, as far as an instruction's time on the clock needs it (Programming Manual section
 * 7, Tables 2.12 to 2.17). Each instruction is charged its own fetch and its own data accesses; in
 * the on-chip ROM and RAM every other fetch is a bus cycle. */

/* What the clock needs of an instruction, in 16 bits.
 * - STATES: its execution states, for BT and BF those of one that does not branch.
 * - SHARES: its pipeline ends in a data access, which falls in a slot with a fetch.
 * - KIND: BT and BF take three states when they branch, and with TRAPA fetch two instructions they
 *   do not execute.
 * - MULTIPLIER: how it uses the multiplier.
 * - LOADS: the register it loads from memory, 1 to 16 for R0 to R15 and 17 for PR. */
enum {
    STATES = 0x000f, SHARES = 0x0010, KIND = 0x0060, MULTIPLIER = 0x0380, LOADS = 0x7c00,
    KIND_SHIFT = 5, MULTIPLIER_SHIFT = 7, LOADS_SHIFT = 10,
    PLAIN = 0, CONDITIONAL = 1, TRAP = 2,
    /* MULS/MULU; MAC.W; STS/LDS of MACH/MACL and CLRMAC; LDS.L into MACH/MACL; STS.L from them. */
    NO_MULTIPLIER = 0, MULTIPLY = 1, MULTIPLY_MEMORY = 2, REGISTER = 3, MEMORY = 4, STORE = 5,
    PR = 17, MULTIPLIER_STATES = 3,
};

static uint16_t make(unsigned states, bool shares, unsigned kind, unsigned multiplier, unsigned loads) {
    return (uint16_t)(states | (shares ? SHARES : 0u) | kind << KIND_SHIFT | multiplier << MULTIPLIER_SHIFT |
                      loads << LOADS_SHIFT);
}

static uint16_t shape_of(uint16_t op) {
    const unsigned n = op >> 8 & 15, low = op & 15, low8 = op & 0xff;
    const uint16_t plain = make(1, false, PLAIN, NO_MULTIPLIER, 0), store = make(1, true, PLAIN, NO_MULTIPLIER, 0),
                   load = make(1, true, PLAIN, NO_MULTIPLIER, n + 1), load_r0 = make(1, true, PLAIN, NO_MULTIPLIER, 1);
    const bool memory = low <= 2 || (low >= 4 && low <= 6);
    switch (op >> 12) {
    case 0x0:
        if (low >= 4 && low <= 6) return store;           /* MOV Rm,@(R0,Rn) */
        if (low >= 0xc && low <= 0xe) return load;        /* MOV @(R0,Rm),Rn */
        switch (low8) {
        case 0x0a: case 0x1a: return make(1, true, PLAIN, REGISTER, n + 1); /* STS MACH/MACL,Rn */
        case 0x28: return make(1, true, PLAIN, REGISTER, 0);                /* CLRMAC */
        case 0x0b: return make(2, false, PLAIN, NO_MULTIPLIER, 0);          /* RTS */
        case 0x1b: return make(3, false, PLAIN, NO_MULTIPLIER, 0);          /* SLEEP */
        case 0x2b: return make(4, false, PLAIN, NO_MULTIPLIER, 0);          /* RTE */
        default: return plain;
        }
    case 0x1: return store;                                /* MOV.L Rm,@(disp,Rn) */
    case 0x2:
        if (memory) return store;                          /* MOV Rm,@Rn and MOV Rm,@-Rn */
        return low >= 0xe ? make(1, true, PLAIN, MULTIPLY, 0) : plain; /* MULU and MULS */
    case 0x4:
        if (low == 0xf) return make(3, true, PLAIN, MULTIPLY_MEMORY, 0); /* MAC.W */
        switch (low8) {
        case 0x02: case 0x12: return make(1, true, PLAIN, STORE, 0);     /* STS.L MACH/MACL,@-Rn */
        case 0x22: return store;                                         /* STS.L PR,@-Rn */
        case 0x03: case 0x13: case 0x23: return make(2, true, PLAIN, NO_MULTIPLIER, 0); /* STC.L */
        case 0x06: case 0x16: return make(1, true, PLAIN, MEMORY, 0);    /* LDS.L @Rm+,MACH/MACL */
        case 0x26: return make(1, true, PLAIN, NO_MULTIPLIER, PR);       /* LDS.L @Rm+,PR */
        case 0x07: case 0x17: case 0x27: return make(3, false, PLAIN, NO_MULTIPLIER, 0); /* LDC.L */
        case 0x0a: case 0x1a: return make(1, true, PLAIN, REGISTER, 0);  /* LDS Rm,MACH/MACL */
        case 0x0b: case 0x2b: return make(2, false, PLAIN, NO_MULTIPLIER, 0); /* JSR and JMP */
        case 0x1b: return make(4, true, PLAIN, NO_MULTIPLIER, 0);        /* TAS.B */
        default: return plain;
        }
    case 0x5: return load;                                 /* MOV.L @(disp,Rm),Rn */
    case 0x6: return memory ? load : plain;                /* MOV @Rm,Rn and MOV @Rm+,Rn */
    case 0x8:
        switch (n) {
        case 0x0: case 0x1: return store;                  /* MOV R0,@(disp,Rn) */
        case 0x4: case 0x5: return load_r0;                /* MOV @(disp,Rm),R0 */
        case 0x9: case 0xb: return make(1, false, CONDITIONAL, NO_MULTIPLIER, 0); /* BT and BF */
        default: return plain;
        }
    case 0x9: case 0xd: return load;                       /* MOV @(disp,PC),Rn */
    case 0xa: case 0xb: return make(2, false, PLAIN, NO_MULTIPLIER, 0); /* BRA and BSR */
    case 0xc:
        switch (n) {
        case 0x0: case 0x1: case 0x2: return store;        /* MOV R0,@(disp,GBR) */
        case 0x3: return make(8, false, TRAP, NO_MULTIPLIER, 0); /* TRAPA */
        case 0x4: case 0x5: case 0x6: return load_r0;      /* MOV @(disp,GBR),R0 */
        case 0xc: return make(3, false, PLAIN, NO_MULTIPLIER, 0); /* TST.B */
        case 0xd: case 0xe: case 0xf: return make(3, true, PLAIN, NO_MULTIPLIER, 0); /* AND.B, XOR.B, OR.B */
        default: return plain;
        }
    default: return plain;
    }
}

static uint16_t shapes[0x10000];

static inline uint32_t bit_of(unsigned reg) { return (uint32_t)1 << reg; }

/* The registers an instruction uses as it executes, operands and address bases: bit r for Rr and
 * bit 16 for PR. MAC.W waits for no load (section 7.5). */
static uint32_t reads(uint16_t op) {
    const uint32_t n = bit_of(op >> 8 & 15), m = bit_of(op >> 4 & 15), r0 = bit_of(0), sp = bit_of(15), pr = bit_of(16);
    const unsigned high = op >> 8 & 15, low = op & 15, low8 = op & 0xff;
    switch (op >> 12) {
    case 0x0:
        if (low >= 4 && low <= 6) return m | n | r0;
        if (low >= 0xc && low <= 0xe) return m | r0;
        if (low8 == 0x2a || low8 == 0x0b) return pr;       /* STS PR,Rn and RTS */
        return low8 == 0x2b ? sp : 0;                      /* RTE */
    case 0x1: case 0x2: case 0x3: return m | n;
    case 0x4:
        if (low == 0xf) return 0;
        return low8 == 0x22 ? n | pr : n;                  /* STS.L PR,@-Rn stores PR */
    case 0x5: case 0x6: return m;
    case 0x7: return n;
    case 0x8:
        if (high <= 1) return m | r0;                      /* MOV R0,@(disp,Rn) */
        if (high == 4 || high == 5) return m;              /* MOV @(disp,Rm),R0 */
        return high == 8 ? r0 : 0;                         /* CMP/EQ #imm,R0 */
    case 0xc:
        if (high == 3) return sp;                          /* TRAPA */
        return (high >= 4 && high <= 7) ? 0 : r0;
    default: return 0;
    }
}

void cdbl_cpu_init(void) {
    define_codes();
    for (uint32_t op = 0; op < 0x10000; ++op)
        shapes[op] = shape_of((uint16_t)op);
}

#define P cdbl.pipe

/* Whether that fits a clock at cycle now: a multiply keeps the multiplier three states. */
bool cdbl_pipe_fits(uint64_t now) {
    return P.multiplier_end <= now || P.multiplier_end - now <= MULTIPLIER_STATES;
}

/* Whether the fetch from pc is a bus cycle. A fetch from on-chip ROM or RAM (wide) reads 32 bits, so
 * one at a longword address brings the next instruction with it (section 7.4.2). */
bool cdbl_pipe_bus_fetch(uint32_t pc, bool wide) {
    if (wide && pc == P.paired) {
        P.paired = 0;
        return false;
    }
    P.paired = (wide && !(pc & 2)) ? pc + 2 : 0;
    return true;
}

void cdbl_pipe_begin(uint16_t opcode, bool bus) {
    P.shape = shapes[opcode];
    P.fetched = bus;
    P.fetches = bus ? 1 : 0;
    P.accesses = 0;
    P.waits = P.loaded && (reads(opcode) >> (P.loaded - 1) & 1);
    P.loaded = 0;
}

/* A BT or BF that branched, and TRAPA, fetch the two instructions after them (section 6.5.2). */
bool cdbl_pipe_overruns(bool branched) {
    const unsigned kind = (P.shape & KIND) >> KIND_SHIFT;
    return kind == TRAP || (kind == CONDITIONAL && branched);
}

/* The instruction ended at cycle now with its bus cycles passed. Returns the states it still takes:
 * its slots without a bus cycle, a wait for the register the instruction before it loaded, and a
 * wait for the multiplier. */
uint64_t cdbl_pipe_finish(uint64_t now, bool branched, bool slot) {
    const unsigned kind = (P.shape & KIND) >> KIND_SHIFT, multiplier = (P.shape & MULTIPLIER) >> MULTIPLIER_SHIFT;
    const bool left = kind == TRAP || (kind == CONDITIONAL && branched);
    const unsigned states = (kind == CONDITIONAL && branched) ? 3 : P.shape & STATES;
    uint64_t rest = P.waits ? 1 : 0;
    if (multiplier == MULTIPLY || multiplier == REGISTER) {
        ++P.accesses;
        ++rest;
    }
    /* The slots a bus cycle fills. Those left take a state each. */
    unsigned filled = P.fetches + P.accesses;
    if ((P.shape & SHARES) && P.fetched && P.accesses)
        --filled;
    if (states > filled)
        rest += states - filled;
    if (multiplier != NO_MULTIPLIER) {
        const uint64_t free = P.multiplier_end + (multiplier == STORE ? 1 : 0);
        if (now + rest < free)
            rest = free - now;
        if (multiplier == MULTIPLY || multiplier == MULTIPLY_MEMORY)
            P.multiplier_end = now + rest + MULTIPLIER_STATES;
    }
    const unsigned reg = (P.shape & LOADS) >> LOADS_SHIFT;
    if (reg && !P.fetched)
        P.loaded = (uint8_t)reg;
    /* The destination of a branch is fetched with a bus cycle of its own. */
    if (slot || left)
        P.paired = 0;
    return rest;
}
