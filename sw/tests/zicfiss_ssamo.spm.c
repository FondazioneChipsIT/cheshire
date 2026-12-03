// Copyright Fondazione Chips-IT.
// Licensed under the Apache License, Version 2.0, see LICENSE for details.
// SPDX-License-Identifier: Apache-2.0
//
// Zicfiss: SSAMOSWAP decode checks per privilege mode. Translation is Bare,
// so an SSAMOSWAP that passes decode faults in the LSU (mcause 7):
//   M : always executes                      -> 7
//   S : menvcfg.SSE ? 7 : 2
//   U : !menvcfg.SSE || !senvcfg.SSE ? 2 : 7
//   VS: !menvcfg.SSE ? 2 : !henvcfg.SSE ? 22 : 7
//   VU: !menvcfg.SSE ? 2 : (!henvcfg.SSE || !senvcfg.SSE) ? 22 : 7

#include <stdint.h>
#include "regs/cheshire.h"
#include "params.h"
#include "util.h"
#include "printf.h"

#define SSE_BIT 0x8

static volatile uint64_t amo_word __attribute__((aligned(8)));
volatile uint64_t probe_resume, faults, f_cause;

// ecall: back to M at probe_resume. Other traps: record, skip, return to the same mode.
void trap_handler(void);
asm(".section .text                           \n"
    ".balign 4                                \n"
    ".global trap_handler                     \n"
    "trap_handler:                            \n"
    "    addi  sp, sp, -32                    \n"
    "    sd    t0, 8(sp)                      \n"
    "    sd    t1, 16(sp)                     \n"
    "    csrr  t0, mcause                     \n"
    "    li    t1, 8                          \n"
    "    blt   t0, t1, 2f                     \n"
    "    li    t1, 11                         \n"
    "    bgt   t0, t1, 2f                     \n"
    "    li    t0, 0x1800                     \n"
    "    csrs  mstatus, t0                    \n"
    "    li    t0, 1                          \n"
    "    slli  t0, t0, 39                     \n"
    "    csrc  mstatus, t0                    \n"
    "    la    t0, probe_resume               \n"
    "    ld    t0, 0(t0)                      \n"
    "    j     3f                             \n"
    "2:  la    t1, faults                     \n"
    "    ld    t0, 0(t1)                      \n"
    "    addi  t0, t0, 1                      \n"
    "    sd    t0, 0(t1)                      \n"
    "    la    t1, f_cause                    \n"
    "    csrr  t0, mcause                     \n"
    "    sd    t0, 0(t1)                      \n"
    "    csrr  t0, mepc                       \n"
    "    addi  t0, t0, 4                      \n"
    "3:  csrw  mepc, t0                       \n"
    "    ld    t0, 8(sp)                      \n"
    "    ld    t1, 16(sp)                     \n"
    "    addi  sp, sp, 32                     \n"
    "    mret                                 \n");

// Run `ssamoswap.d a0, a1, (a2); ecall` in mode (mpp, mpv)
static void probe(uint64_t mpp, uint64_t mpv) {
    asm volatile("la    t0, 2f            \n"
                 "sd    t0, 0(%0)         \n"
                 "li    t0, 0x1800        \n"
                 "csrc  mstatus, t0       \n"
                 "slli  t1, %1, 11        \n"
                 "csrs  mstatus, t1       \n"
                 "li    t0, 1             \n"
                 "slli  t0, t0, 39        \n"
                 "csrc  mstatus, t0       \n"
                 "slli  t1, %2, 39        \n"
                 "csrs  mstatus, t1       \n"
                 "la    t0, 1f            \n"
                 "csrw  mepc, t0          \n"
                 "li    a1, 0x42          \n"
                 "mv    a2, %3            \n"
                 "mret                    \n"
                 ".balign 4               \n"
                 "1: .word 0x48B6352F     \n" // ssamoswap.d a0, a1, (a2)
                 "ecall                   \n"
                 "2:                      \n"
                 :
                 : "r"(&probe_resume), "r"(mpp), "r"(mpv), "r"(&amo_word)
                 : "t0", "t1", "a0", "a1", "a2", "memory");
}

#define SET_SSE(csr, on)                                                                           \
    do {                                                                                           \
        if (on) asm volatile("csrs " #csr ", %0" : : "r"(SSE_BIT));                                \
        else asm volatile("csrc " #csr ", %0" : : "r"(SSE_BIT));                                   \
    } while (0)

int main(void) {
    asm volatile("csrw mtvec, %0" : : "r"(trap_handler) : "memory");
    asm volatile("csrw satp, zero; csrw 0x280, zero");
    int fail = 0;

    static const struct {
        const char *name;
        int mpp, mpv;
    } modes[] = {{"M", 3, 0}, {"S", 1, 0}, {"U", 0, 0}, {"VS", 1, 1}, {"VU", 0, 1}};

    for (int cfg = 0; cfg < 8; cfg++) {
        int me = cfg & 1, he = (cfg >> 1) & 1, se = (cfg >> 2) & 1;
        SET_SSE(0x30A, me);
        SET_SSE(0x60A, he);
        SET_SSE(0x10A, se);
        int exp[5] = {7, me ? 7 : 2, (!me || !se) ? 2 : 7, !me ? 2 : (!he ? 22 : 7),
                      !me ? 2 : ((!he || !se) ? 22 : 7)};
        for (int m = 0; m < 5; m++) {
            uint64_t n = faults;
            if (m == 0)
                asm volatile("li a1, 0x42; mv a2, %0; .word 0x48B6352F"
                             :
                             : "r"(&amo_word)
                             : "a0", "a1", "a2", "memory");
            else
                probe(modes[m].mpp, modes[m].mpv);
            if (faults != n + 1 || (int)f_cause != exp[m]) {
                printf("[ssamo] %s menv=%d henv=%d senv=%d: faults=%d cause=%d exp=%d\n",
                       modes[m].name, me, he, se, (int)(faults - n), (int)f_cause, exp[m]);
                fail = 1;
            }
        }
    }

    printf("[ssamo] %s\n", fail ? "FAIL" : "PASS");
    return fail;
}
