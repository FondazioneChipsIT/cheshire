// Copyright Fondazione Chips-IT.
// Licensed under the Apache License, Version 2.0, see LICENSE for details.
// SPDX-License-Identifier: Apache-2.0
//
// Zicfilp: the landing pad fault (software check, tval 2) has priority over
// every exception except instruction fetch faults and interrupts. An indirect
// jump onto an instruction raising a lower priority exception must trap with
// mcause 18 / mtval 2.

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
volatile uint64_t lp_mtval = 0;
volatile uint64_t lp_mepc = 0;

// Record the trap, clear MPELP and resume at lp_resume (or skip 4 bytes).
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
    "    la    t0, lp_mtval                   \n"
    "    csrr  t1, mtval                      \n"
    "    sd    t1, 0(t0)                      \n"
    "    la    t0, lp_mepc                    \n"
    "    csrr  t1, mepc                       \n"
    "    sd    t1, 0(t0)                      \n"
    "    la    t0, lp_resume                  \n"
    "    ld    t1, 0(t0)                      \n"
    "    sd    zero, 0(t0)                    \n"
    "    bnez  t1, 1f                         \n"
    "    csrr  t1, mepc                       \n"
    "    addi  t1, t1, 4                      \n"
    "1:  csrw  mepc, t1                       \n"
    "    li    t0, 1                          \n"
    "    slli  t0, t0, 41                     \n" // mstatus.MPELP
    "    csrc  mstatus, t0                    \n"
    "    ld    t0, 0(sp)                      \n"
    "    ld    t1, 8(sp)                      \n"
    "    addi  sp, sp, 32                     \n"
    "    mret                                 \n");

static volatile uint64_t buf[2];

// Jump (jr t1, ELP = LP_EXPECTED) onto `target`; the handler resumes after it.
// The address of the target is returned in `tgt`.
#define LAND_ON(target, tgt)                                                                       \
    asm volatile("la    t0, 2f            \n"                                                      \
                 "sd    t0, 0(%1)         \n"                                                      \
                 "csrs  0x747, %2         \n"                                                      \
                 "la    t1, 1f            \n"                                                      \
                 "mv    %0, t1            \n"                                                      \
                 "jr    t1                \n"                                                      \
                 ".balign 4               \n"                                                      \
                 "1:                      \n" target "\n"                                          \
                 "2:                      \n"                                                      \
                 "csrc  0x747, %2         \n"                                                      \
                 : "=&r"(tgt)                                                                      \
                 : "r"(&lp_resume), "r"(MSECCFG_MLPE), "r"(&buf[0])                                \
                 : "t0", "t1", "a0", "memory")

static int check(const char *name, uint64_t traps_before, uint64_t tgt, uint64_t exp_cause,
                 uint64_t exp_tval) {
    int ok = lp_traps == traps_before + 1 && lp_mcause == exp_cause && lp_mepc == tgt &&
             (exp_tval == ~0ull || lp_mtval == exp_tval);
    if (!ok)
        printf("[lp_prio] %s: traps=%d mcause=%d mtval=0x%lx\n", name,
               (int)(lp_traps - traps_before), (int)lp_mcause, lp_mtval);
    return !ok;
}

int main(void) {
    uint32_t rtc_freq = *reg32(&__base_regs, CHESHIRE_RTC_FREQ_REG_OFFSET);
    uint64_t reset_freq = clint_get_core_freq(rtc_freq, 2500);
    uart_init(&__base_uart, reset_freq, __BOOT_BAUDRATE);

    asm volatile("csrw mtvec, %0" : : "r"(lp_trap_handler) : "memory");

    int fail = 0;
    uint64_t n, tgt;

    n = lp_traps;
    LAND_ON(".word 0x00000000", tgt); // illegal instruction (decoder)
    fail |= check("illegal", n, tgt, 18, 2);

    n = lp_traps;
    LAND_ON("ecall", tgt);
    fail |= check("ecall", n, tgt, 18, 2);

    n = lp_traps;
    LAND_ON("ebreak", tgt);
    fail |= check("ebreak", n, tgt, 18, 2);

    n = lp_traps;
    LAND_ON("ld a0, 1(%3)", tgt); // load address misaligned
    fail |= check("ld_misalign", n, tgt, 18, 2);

    n = lp_traps;
    LAND_ON("sd zero, 1(%3)", tgt); // store address misaligned
    fail |= check("sd_misalign", n, tgt, 18, 2);

    n = lp_traps;
    LAND_ON("csrr a0, 0x8ff", tgt); // illegal CSR (raised by the CSR file)
    fail |= check("illegal_csr", n, tgt, 18, 2);

    // Controls: lower priority exception without a pending landing pad keeps
    // its own cause; a valid landing pad does not trap.
    n = lp_traps;
    asm volatile("la t0, 1f; sd t0, 0(%1); la %0, 2f; 2: ecall; 1:"
                 : "=&r"(tgt)
                 : "r"(&lp_resume)
                 : "t0", "memory");
    fail |= check("ecall_no_lp", n, tgt, 11, ~0ull); // CVA6 puts the instruction in mtval

    n = lp_traps;
    LAND_ON(".word 0x00000017", tgt); // lpad 0
    lp_resume = 0;
    if (lp_traps != n) printf("[lp_prio] valid_lpad: traps=%d\n", (int)(lp_traps - n));
    fail |= lp_traps != n;

    printf("[lp_prio] %s\n", fail ? "FAIL" : "PASS");
    uart_write_flush(&__base_uart);
    return fail;
}
