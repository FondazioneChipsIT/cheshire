// Copyright Fondazione Chips-IT.
// Licensed under the Apache License, Version 2.0, see LICENSE for details.
// SPDX-License-Identifier: Apache-2.0
//
// Zicfiss: SSPOPCHK x1 with x1 != shadow stack value raises a software check
// (mcause 18, mtval 3). M-mode with the shadow stack test mode.

#include <stdint.h>
#include "regs/cheshire.h"
#include "params.h"
#include "util.h"
#include "printf.h"

static uint64_t ss_buf[16] __attribute__((aligned(8)));
volatile uint64_t traps, last_cause, last_tval, last_epc;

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
    "    la    t0, last_tval                  \n"
    "    csrr  t1, mtval                      \n"
    "    sd    t1, 0(t0)                      \n"
    "    la    t0, last_epc                   \n"
    "    csrr  t1, mepc                       \n"
    "    sd    t1, 0(t0)                      \n"
    "    addi  t1, t1, 4                      \n"
    "    csrw  mepc, t1                       \n"
    "    ld    t0, 0(sp)                      \n"
    "    ld    t1, 8(sp)                      \n"
    "    addi  sp, sp, 16                     \n"
    "    mret                                 \n");

int main(void) {
    asm volatile("csrw mtvec, %0" : : "r"(ss_trap_handler) : "memory");
    uint64_t top = (uint64_t)&ss_buf[16];
    asm volatile("csrw 0x011, %0" : : "r"(top));
    asm volatile("csrw 0xCA0, %0" : : "r"(1));

    uint64_t epc, ssp;
    asm volatile("li ra, 0x7777            \n"
                 ".word 0xCE104073         \n" // sspush x1
                 "li ra, 0x1111            \n"
                 "la %0, 1f                \n"
                 "1: .word 0xCDC0C073      \n" // sspopchk x1: mismatch
                 "csrr %1, 0x011           \n"
                 : "=&r"(epc), "=&r"(ssp)
                 :
                 : "ra", "memory");
    asm volatile("csrw 0xCA0, zero");

    int ok = traps == 1 && last_cause == 18 && last_tval == 3 && last_epc == epc;
    printf("[popchk] traps=%d mcause=%d mtval=%d epc=%s ssp=%s: %s\n", (int)traps,
           (int)last_cause, (int)last_tval, last_epc == epc ? "ok" : "other",
           ssp == top - 8 ? "unchanged" : (ssp == top ? "popped" : "other"), ok ? "PASS" : "FAIL");
    return !ok;
}
