// Copyright Fondazione Chips-IT.
// Licensed under the Apache License, Version 2.0, see LICENSE for details.
// SPDX-License-Identifier: Apache-2.0
//
// Zicfiss: with satp.MODE (vsatp.MODE when V=1) = Bare and an effective
// privilege below M, shadow stack accesses raise a store/AMO access-fault
// (mcause 7) and do not update ssp.

#include <stdint.h>
#include "regs/cheshire.h"
#include "params.h"
#include "util.h"
#include "printf.h"

#define SSE_BIT 0x8

static uint64_t ss_buf[16] __attribute__((aligned(8)));
static volatile uint64_t amo_word __attribute__((aligned(8)));
volatile uint64_t probe_resume, faults, f_cause, f_tval;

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
    "    li    t0, 0x1800                     \n" // ecall: MPP = M, MPV = 0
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
    "    la    t1, f_tval                     \n"
    "    csrr  t0, mtval                      \n"
    "    sd    t0, 0(t1)                      \n"
    "    csrr  t0, mepc                       \n"
    "    lhu   t1, 0(t0)                      \n"
    "    andi  t1, t1, 3                      \n"
    "    addi  t0, t0, 2                      \n"
    "    xori  t1, t1, 3                      \n"
    "    bnez  t1, 3f                         \n"
    "    addi  t0, t0, 2                      \n"
    "3:  csrw  mepc, t0                       \n"
    "    ld    t0, 8(sp)                      \n"
    "    ld    t1, 16(sp)                     \n"
    "    addi  sp, sp, 32                     \n"
    "    mret                                 \n");

// Run `insn; ecall` in mode (mpp, mpv); ra = 0x7777, a1 = 0x42, a2 = &amo_word
#define PROBE(insn, mpp, mpv)                                                                      \
    asm volatile("la    t0, 2f            \n"                                                      \
                 "sd    t0, 0(%0)         \n"                                                      \
                 "li    t0, 0x1800        \n"                                                      \
                 "csrc  mstatus, t0       \n"                                                      \
                 "slli  t1, %1, 11        \n"                                                      \
                 "csrs  mstatus, t1       \n"                                                      \
                 "li    t0, 1             \n"                                                      \
                 "slli  t0, t0, 39        \n"                                                      \
                 "csrc  mstatus, t0       \n"                                                      \
                 "slli  t1, %2, 39        \n"                                                      \
                 "csrs  mstatus, t1       \n"                                                      \
                 "la    t0, 1f            \n"                                                      \
                 "csrw  mepc, t0          \n"                                                      \
                 "li    ra, 0x7777        \n"                                                      \
                 "li    a1, 0x42          \n"                                                      \
                 "mv    a2, %3            \n"                                                      \
                 "mret                    \n"                                                      \
                 ".balign 4               \n"                                                      \
                 "1: " insn "             \n"                                                      \
                 "ecall                   \n"                                                      \
                 "2:                      \n"                                                      \
                 :                                                                                 \
                 : "r"(&probe_resume), "r"((uint64_t)(mpp)), "r"((uint64_t)(mpv)),                 \
                   "r"(&amo_word)                                                                  \
                 : "ra", "t0", "t1", "a0", "a1", "a2", "memory")

static int fail;

static uint64_t ssp_read(void) {
    uint64_t v;
    asm volatile("csrr %0, 0x011" : "=r"(v));
    return v;
}

static void expect_fault(const char *name, uint64_t n0, uint64_t ssp0, uint64_t tval) {
    if (faults != n0 + 1 || f_cause != 7 || f_tval != tval || ssp_read() != ssp0) {
        printf("[ss_bare] %s: faults=%d cause=%d tval=%lx (exp %lx) ssp %s\n", name,
               (int)(faults - n0), (int)f_cause, f_tval, tval,
               ssp_read() == ssp0 ? "unchanged" : "CHANGED");
        fail = 1;
    }
}

int main(void) {
    asm volatile("csrw mtvec, %0" : : "r"(trap_handler) : "memory");
    asm volatile("csrw satp, zero; csrw 0x280, zero"); // satp, vsatp = Bare
    asm volatile("csrs 0x30A, %0" : : "r"(SSE_BIT));   // menvcfg.SSE
    asm volatile("csrs 0x60A, %0" : : "r"(SSE_BIT));   // henvcfg.SSE
    asm volatile("csrs 0x10A, %0" : : "r"(SSE_BIT));   // senvcfg.SSE
    uint64_t top = (uint64_t)&ss_buf[16], n;
    asm volatile("csrw 0x011, %0" : : "r"(top));

    n = faults;
    PROBE(".half 0x6081", 1, 0); // c.sspush x1
    expect_fault("S c.sspush", n, top, top - 8);
    n = faults;
    PROBE(".word 0xCE104073", 1, 0); // sspush x1
    expect_fault("S sspush", n, top, top - 8);
    n = faults;
    PROBE(".word 0xCDC0C073", 1, 0); // sspopchk x1
    expect_fault("S sspopchk", n, top, top);
    n = faults;
    PROBE(".word 0x48B6352F", 1, 0); // ssamoswap.d a0, a1, (a2)
    expect_fault("S ssamoswap.d", n, top, (uint64_t)&amo_word);
    n = faults;
    PROBE(".word 0xCDC042F3", 1, 0); // ssrdp t0: no memory access
    if (faults != n) {
        printf("[ss_bare] S ssrdp faulted (cause %d)\n", (int)f_cause);
        fail = 1;
    }
    n = faults;
    PROBE(".word 0xCE104073", 0, 0);
    expect_fault("U sspush", n, top, top - 8);
    n = faults;
    PROBE(".word 0xCE104073", 1, 1);
    expect_fault("VS sspush", n, top, top - 8);
    n = faults;
    PROBE(".word 0xCE104073", 0, 1);
    expect_fault("VU sspush", n, top, top - 8);

    // M-mode with the shadow stack test mode: effective M, no fault
    asm volatile("csrw 0xCA0, %0" : : "r"(1));
    n = faults;
    asm volatile("li ra, 0x7777; .word 0xCE104073" : : : "ra", "memory");
    if (faults != n || ssp_read() != top - 8 || ss_buf[15] != 0x7777) {
        printf("[ss_bare] M sspush: faults=%d ssp=%lx\n", (int)(faults - n), ssp_read());
        fail = 1;
    }
    asm volatile("csrw 0x011, %0" : : "r"(top));
    // MPRV = 1, MPP = S: effective S with Bare satp, fault
    n = faults;
    asm volatile("li t0, 0x1800; csrc mstatus, t0; li t0, 0x800; csrs mstatus, t0  \n"
                 "li t0, 0x20000; csrs mstatus, t0                                 \n" // MPRV
                 "li ra, 0x7777; .word 0xCE104073                                  \n"
                 "li t0, 0x20000; csrc mstatus, t0                                 \n"
                 :
                 :
                 : "t0", "ra", "memory");
    expect_fault("M+MPRV(S) sspush", n, top, top - 8);
    asm volatile("csrw 0xCA0, zero");

    // SSAMOSWAP in M always faults
    n = faults;
    asm volatile("mv a2, %0; li a1, 0x42; .word 0x48B6352F"
                 :
                 : "r"(&amo_word)
                 : "a0", "a1", "a2", "memory");
    expect_fault("M ssamoswap.d", n, top, (uint64_t)&amo_word);

    printf("[ss_bare] %s\n", fail ? "FAIL" : "PASS");
    return fail;
}
