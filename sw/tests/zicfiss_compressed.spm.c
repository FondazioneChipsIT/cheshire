// Copyright Fondazione Chips-IT.
// Licensed under the Apache License, Version 2.0, see LICENSE for details.
// SPDX-License-Identifier: Apache-2.0
//
// Zicfiss compressed encodings: c.sspush x1 = C.MOP.1 = 0x6081 and
// c.sspopchk x5 = C.MOP.5 = 0x6281 (quadrant C1). 0x6082 / 0x6282 are
// c.ldsp ra/t0, 0(sp) and must stay loads. M-mode, shadow stack test mode.

#include <stdint.h>
#include "regs/cheshire.h"
#include "params.h"
#include "util.h"
#include "printf.h"

static uint64_t ss_buf[16] __attribute__((aligned(8)));
volatile uint64_t traps, last_cause;

// Saves at 8/16(sp): never uses the c.ldsp x, 0(sp) forms under test
void ss_trap_handler(void);
asm(".section .text                           \n"
    ".balign 4                                \n"
    ".global ss_trap_handler                  \n"
    "ss_trap_handler:                         \n"
    "    addi  sp, sp, -32                    \n"
    "    sd    t0, 8(sp)                      \n"
    "    sd    t1, 16(sp)                     \n"
    "    la    t0, traps                      \n"
    "    ld    t1, 0(t0)                      \n"
    "    addi  t1, t1, 1                      \n"
    "    sd    t1, 0(t0)                      \n"
    "    la    t0, last_cause                 \n"
    "    csrr  t1, mcause                     \n"
    "    sd    t1, 0(t0)                      \n"
    "    csrr  t0, mepc                       \n"
    "    lhu   t1, 0(t0)                      \n"
    "    andi  t1, t1, 3                      \n"
    "    addi  t0, t0, 2                      \n"
    "    xori  t1, t1, 3                      \n"
    "    bnez  t1, 1f                         \n" // compressed: +2
    "    addi  t0, t0, 2                      \n" // 32-bit: +4
    "1:  csrw  mepc, t0                       \n"
    "    ld    t0, 8(sp)                      \n"
    "    ld    t1, 16(sp)                     \n"
    "    addi  sp, sp, 32                     \n"
    "    mret                                 \n");

static int fail;

static void expect(const char *name, uint64_t got, uint64_t exp) {
    if (got != exp) {
        printf("[c_ss] %s: got %lx exp %lx\n", name, got, exp);
        fail = 1;
    }
}

static uint64_t ssp_read(void) {
    uint64_t v;
    asm volatile("csrr %0, 0x011" : "=r"(v));
    return v;
}

// c.ldsp ra, 0(sp) and c.ldsp t0, 0(sp): both must load 0x1234
static void check_ldsp(const char *tag) {
    uint64_t ra_v, t0_v, ssp0 = ssp_read(), n = traps;
    asm volatile("addi sp, sp, -16    \n"
                 "li   t1, 0x1234     \n"
                 "sd   t1, 0(sp)      \n"
                 "li   ra, 0          \n"
                 "li   t0, 0          \n"
                 ".half 0x6082        \n" // c.ldsp ra, 0(sp)
                 ".half 0x6282        \n" // c.ldsp t0, 0(sp)
                 "mv   %0, ra         \n"
                 "mv   %1, t0         \n"
                 "addi sp, sp, 16     \n"
                 : "=&r"(ra_v), "=&r"(t0_v)
                 :
                 : "ra", "t0", "t1", "memory");
    if (ra_v != 0x1234 || t0_v != 0x1234 || ssp_read() != ssp0 || traps != n) {
        printf("[c_ss] %s c.ldsp: ra=%lx t0=%lx ssp %s traps=%d\n", tag, ra_v, t0_v,
               ssp_read() == ssp0 ? "unchanged" : "CHANGED", (int)(traps - n));
        fail = 1;
    }
}

int main(void) {
    asm volatile("csrw mtvec, %0" : : "r"(ss_trap_handler) : "memory");
    uint64_t top = (uint64_t)&ss_buf[16];
    asm volatile("csrw 0x011, %0" : : "r"(top));

    // xSSE = 1
    asm volatile("csrw 0xCA0, %0" : : "r"(1));
    asm volatile("li ra, 0x7777; .half 0x6081" : : : "ra", "memory"); // c.sspush x1
    expect("c.sspush ssp", ssp_read(), top - 8);
    expect("c.sspush mem", ss_buf[15], 0x7777);
    asm volatile("li t0, 0x7777; .half 0x6281" : : : "t0", "memory"); // c.sspopchk x5
    expect("c.sspopchk ssp", ssp_read(), top);
    expect("traps (xSSE=1)", traps, 0);
    check_ldsp("xSSE=1");

    // xSSE = 0: C.MOP.1/5 are no-ops, c.ldsp still loads
    asm volatile("csrw 0xCA0, zero");
    asm volatile("li ra, 0x7777; .half 0x6081" : : : "ra", "memory");
    asm volatile("li t0, 0x1111; .half 0x6281" : : : "t0", "memory");
    expect("c.mop.1/5 ssp (xSSE=0)", ssp_read(), top);
    expect("traps (xSSE=0)", traps, 0);
    check_ldsp("xSSE=0");

    printf("[c_ss] %s (traps %d, last mcause %d)\n", fail ? "FAIL" : "PASS", (int)traps,
           (int)last_cause);
    return fail;
}
