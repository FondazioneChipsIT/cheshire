// Copyright Fondazione Chips-IT.
// Licensed under the Apache License, Version 2.0, see LICENSE for details.
// SPDX-License-Identifier: Apache-2.0
//
// Zicfiss: only SSPUSH x1/x5 (rd = rs1 = x0), SSPOPCHK x1/x5 (rd = x0) and
// SSRDP (rs1 = x0, rd != x0) are shadow stack instructions. Any other
// MOP.RR.7 / MOP.R.28 keeps the Zimop behavior: rd = 0, no shadow stack access.
// Runs in M-mode with the shadow stack test mode (xSSE = 1).

#include <stdint.h>
#include "regs/cheshire.h"
#include "params.h"
#include "util.h"
#include "printf.h"

static uint64_t ss_buf[16] __attribute__((aligned(8)));
volatile uint64_t traps, last_cause;

void ss_trap_handler(void);
asm(".section .text                           \n"
    ".balign 4                                \n"
    ".global ss_trap_handler                  \n"
    "ss_trap_handler:                         \n"
    "    addi  sp, sp, -16                    \n"
    "    sd    t0, 0(sp)                      \n"
    "    sd    t1, 8(sp)                      \n"
    "    la    t0, traps                      \n"
    "    ld    t1, 0(t0)                      \n"
    "    addi  t1, t1, 1                      \n"
    "    sd    t1, 0(t0)                      \n"
    "    la    t0, last_cause                 \n"
    "    csrr  t1, mcause                     \n"
    "    sd    t1, 0(t0)                      \n"
    "    csrr  t0, mepc                       \n"
    "    addi  t0, t0, 4                      \n"
    "    csrw  mepc, t0                       \n"
    "    ld    t0, 0(sp)                      \n"
    "    ld    t1, 8(sp)                      \n"
    "    addi  sp, sp, 16                     \n"
    "    mret                                 \n");

static uint64_t ssp_read(void) {
    uint64_t v;
    asm volatile("csrr %0, 0x011" : "=r"(v));
    return v;
}

static int fail;

static void expect(const char *name, uint64_t got, uint64_t exp) {
    if (got != exp) {
        printf("[mop] %s: got %lx exp %lx\n", name, got, exp);
        fail = 1;
    }
}

// Run one encoding with x7 = 0x1234, x11 = 0x5555, x6 = 0x6666, x1 = 0x7777.
// Returns x7 afterwards.
#define RUN_WORD(word)                                                                             \
    ({                                                                                             \
        uint64_t x7;                                                                               \
        asm volatile("li ra, 0x7777        \n"                                                     \
                     "li t1, 0x6666        \n"                                                     \
                     "li a1, 0x5555        \n"                                                     \
                     "li t2, 0x1234        \n"                                                     \
                     ".word " #word "      \n"                                                     \
                     "mv %0, t2            \n"                                                     \
                     : "=r"(x7)                                                                    \
                     :                                                                             \
                     : "ra", "t1", "t2", "a1", "memory");                                          \
        x7;                                                                                        \
    })

int main(void) {
    asm volatile("csrw mtvec, %0" : : "r"(ss_trap_handler) : "memory");
    uint64_t top = (uint64_t)&ss_buf[16];
    asm volatile("csrw 0x011, %0" : : "r"(top));
    asm volatile("csrw 0xCA0, %0" : : "r"(1)); // test mode: xSSE = 1 in M

    uint64_t x7;

    // MOP.RR.7 x7, x2, x11 (report example): Zimop, x7 = 0
    x7 = RUN_WORD(0xCEB143F3);
    expect("mop.rr.7 x7,x2,x11: x7", x7, 0);
    expect("mop.rr.7 x7,x2,x11: ssp", ssp_read(), top);

    // MOP.RR.7 x0, x0, x11: rs2 not x1/x5
    RUN_WORD(0xCEB04073);
    expect("mop.rr.7 x0,x0,x11: ssp", ssp_read(), top);

    // MOP.RR.7 x0, x2, x1: rs1 != x0
    RUN_WORD(0xCE114073);
    expect("mop.rr.7 x0,x2,x1: ssp", ssp_read(), top);

    // MOP.R.28 x7, x1: rd != x0, Zimop, x7 = 0
    x7 = RUN_WORD(0xCDC0C3F3);
    expect("mop.r.28 x7,x1: x7", x7, 0);
    expect("mop.r.28 x7,x1: ssp", ssp_read(), top);

    // MOP.R.28 x0, x6: rs1 not x1/x5 (as SSPOPCHK it would fault: x6 != shadow value)
    RUN_WORD(0xCDC34073);
    expect("mop.r.28 x0,x6: ssp", ssp_read(), top);

    expect("traps so far", traps, 0);

    // Controls: SSPUSH x1, SSRDP x7, SSPOPCHK x1
    RUN_WORD(0xCE104073);
    expect("sspush x1: ssp", ssp_read(), top - 8);
    expect("sspush x1: mem", ss_buf[15], 0x7777);
    x7 = RUN_WORD(0xCDC043F3); // ssrdp x7
    expect("ssrdp x7", x7, top - 8);
    RUN_WORD(0xCDC0C073);      // sspopchk x1
    expect("sspopchk x1: ssp", ssp_read(), top);
    expect("traps", traps, 0);

    asm volatile("csrw 0xCA0, zero");
    printf("[mop] %s (last mcause %d)\n", fail ? "FAIL" : "PASS", (int)last_cause);
    return fail;
}
