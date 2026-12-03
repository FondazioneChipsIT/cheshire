// Copyright Fondazione Chips-IT.
// Licensed under the Apache License, Version 2.0, see LICENSE for details.
// SPDX-License-Identifier: Apache-2.0
//
// Zicfilp and Debug Mode. Needs the testbench debugger sequence (+CFI_DBG):
// the TB halts the hart in the spin loop (MPELP must be preserved), single
// steps `jr t1` (dcsr.pelp must become LP_EXPECTED) and resumes: dret restores
// ELP, so the target (not an lpad) must raise a software check.

#include "regs/cheshire.h"
#include "dif/clint.h"
#include "dif/uart.h"
#include "params.h"
#include "util.h"
#include "printf.h"

#define MSECCFG_MLPE (1 << 10)

volatile uint64_t lp_resume = 0;
volatile uint64_t lp_traps = 0;
volatile uint64_t lp_mcause = 0;
volatile uint64_t lp_mepc = 0;

void lp_trap_handler(void);
asm(".section .text                           \n"
    ".balign 4                                \n"
    ".global lp_trap_handler                  \n"
    "lp_trap_handler:                         \n"
    "    addi  sp, sp, -32                    \n"
    "    sd    t0, 0(sp)                      \n"
    "    sd    t1, 8(sp)                      \n"
    "    la    t0, lp_traps                   \n"
    "    ld    t1, 0(t0)                      \n"
    "    addi  t1, t1, 1                      \n"
    "    sd    t1, 0(t0)                      \n"
    "    la    t0, lp_mcause                  \n"
    "    csrr  t1, mcause                     \n"
    "    sd    t1, 0(t0)                      \n"
    "    la    t0, lp_mepc                    \n"
    "    csrr  t1, mepc                       \n"
    "    sd    t1, 0(t0)                      \n"
    "    la    t0, lp_resume                  \n"
    "    ld    t1, 0(t0)                      \n"
    "    csrw  mepc, t1                       \n"
    "    li    t0, 1                          \n"
    "    slli  t0, t0, 41                     \n" // mstatus.MPELP
    "    csrc  mstatus, t0                    \n"
    "    ld    t0, 0(sp)                      \n"
    "    ld    t1, 8(sp)                      \n"
    "    addi  sp, sp, 32                     \n"
    "    mret                                 \n");

int main(void) {
    asm volatile("csrw mtvec, %0" : : "r"(lp_trap_handler) : "memory");

    volatile uint32_t *ready = reg32(&__base_regs, CHESHIRE_SCRATCH_8_REG_OFFSET);
    volatile uint32_t *site = reg32(&__base_regs, CHESHIRE_SCRATCH_9_REG_OFFSET);
    uint64_t target;

    asm volatile("la    t0, 5f              \n"
                 "sd    t0, 0(%1)           \n" // lp_resume
                 "la    t0, 3f              \n"
                 "sw    t0, 0(%3)           \n" // scratch 9 = address of the jump
                 "li    t0, 1               \n"
                 "slli  t0, t0, 41          \n"
                 "csrs  mstatus, t0         \n" // MPELP = 1: must survive the halt
                 "csrs  0x747, %2           \n" // MLPE
                 "la    t1, 4f              \n"
                 "mv    %0, t1              \n"
                 "li    t0, 1               \n"
                 "sw    t0, 0(%4)           \n" // scratch 8 = ready
                 "1: j 1b                   \n" // halted here, dpc moved to 3f
                 ".balign 4                 \n"
                 "3: jr t1                  \n" // single stepped
                 "nop                       \n"
                 ".balign 4                 \n"
                 "4: nop                    \n" // not an lpad: must trap
                 "nop                       \n"
                 "5: csrc 0x747, %2         \n"
                 : "=&r"(target)
                 : "r"(&lp_resume), "r"(MSECCFG_MLPE), "r"(site), "r"(ready)
                 : "t0", "t1", "memory");

    int ok = lp_traps == 1 && lp_mcause == 18 && lp_mepc == target;
    printf("[lp_dbg] traps=%d mcause=%d mepc=%s: %s\n", (int)lp_traps, (int)lp_mcause,
           lp_mepc == target ? "target" : "other", ok ? "PASS" : "FAIL");
    return !ok;
}
