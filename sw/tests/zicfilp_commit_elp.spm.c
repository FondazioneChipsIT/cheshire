// Copyright Fondazione Chips-IT.
// Licensed under the Apache License, Version 2.0, see LICENSE for details.
// SPDX-License-Identifier: Apache-2.0
//
// Zicfilp regression: the landing pad state (ELP and the tracked x7 label
// LPL) must only be updated by instructions that actually retire.
//
// CVA6 does not acknowledge commit port 1 when the instruction on port 0 has
// fu == CSR (CSR ops, FENCE, FENCE.I, SFENCE.VMA, ...) or when port 0 itself is
// not acknowledged (FENCE waiting for the store buffer, halt, CSR exception,
// ...). lpad_unit/lpad_port used to update ELP/LPL from every valid commit
// port regardless of the acknowledge, e.g. setting ELP = LPAD_EXPECTED for an
// indirect jump that has not retired yet. One cycle later the oldest
// instruction (the stalled one on port 0, or the jump itself) raises a
// spurious software-check exception (mcause 18, mtval 2), even though the jump
// target is a valid landing pad.
//
// Every scenario below performs a legal indirect jump (jr t1, rs1 = x6) onto a
// valid lpad, so a correct core takes no software-check trap at all. The trap
// handler counts software-check traps, clears MPELP and returns to the
// faulting instruction so that the test can carry on and report all
// scenarios.

#include "regs/cheshire.h"
#include "dif/clint.h"
#include "dif/uart.h"
#include "params.h"
#include "util.h"
#include "printf.h"

#define CSR_MSECCFG 0x747
#define MSECCFG_MLPE (1 << 10)

#define ITERATIONS 4

volatile uint64_t lp_trap_count = 0;      // software-check traps (mcause 18)
volatile uint64_t lp_resume_count = 0;    // expected traps redirected to lp_resume
volatile uint64_t lp_bad_trap_count = 0;  // anything else
volatile uint64_t lp_resume = 0;          // if set, the next non-sw-check trap resumes here
volatile uint64_t lp_last_mepc = 0;
volatile uint64_t lp_last_mtval = 0;

// Trap handler. It uses only direct jumps, so it is safe with landing pads
// enforced (and ELP is cleared on trap entry anyway).
//  - software check: count, clear mstatus.MPELP so that mret does not restore
//    ELP = LPAD_EXPECTED, and return to the faulting instruction;
//  - other trap with lp_resume set: count as expected, resume at lp_resume;
//  - other trap: count as unexpected, skip the (4-byte) faulting instruction.
void lp_trap_handler(void);
asm(".section .text                           \n"
    ".balign 4                                \n"
    ".global lp_trap_handler                  \n"
    "lp_trap_handler:                         \n"
    "    addi  sp, sp, -32                    \n"
    "    sd    t0, 0(sp)                      \n"
    "    sd    t1, 8(sp)                      \n"
    "    csrr  t0, mcause                     \n"
    "    li    t1, 18                         \n"
    "    beq   t0, t1, 3f                     \n"
    "    la    t0, lp_resume                  \n"
    "    ld    t1, 0(t0)                      \n"
    "    beqz  t1, 1f                         \n"
    "    sd    zero, 0(t0)                    \n"
    "    csrw  mepc, t1                       \n"
    "    la    t0, lp_resume_count            \n"
    "    ld    t1, 0(t0)                      \n"
    "    addi  t1, t1, 1                      \n"
    "    sd    t1, 0(t0)                      \n"
    "    j     4f                             \n"
    "1:                                       \n"
    "    la    t0, lp_bad_trap_count          \n"
    "    ld    t1, 0(t0)                      \n"
    "    addi  t1, t1, 1                      \n"
    "    sd    t1, 0(t0)                      \n"
    "    csrr  t0, mepc                       \n"
    "    addi  t0, t0, 4                      \n"
    "    csrw  mepc, t0                       \n"
    "    j     4f                             \n"
    "3:                                       \n"
    "    la    t0, lp_trap_count              \n"
    "    ld    t1, 0(t0)                      \n"
    "    addi  t1, t1, 1                      \n"
    "    sd    t1, 0(t0)                      \n"
    "    la    t0, lp_last_mepc               \n"
    "    csrr  t1, mepc                       \n"
    "    sd    t1, 0(t0)                      \n"
    "    la    t0, lp_last_mtval              \n"
    "    csrr  t1, mtval                      \n"
    "    sd    t1, 0(t0)                      \n"
    "4:                                       \n"
    "    li    t0, 1                          \n"
    "    slli  t0, t0, 41                     \n" // mstatus.MPELP
    "    csrc  mstatus, t0                    \n"
    "    ld    t0, 0(sp)                      \n"
    "    ld    t1, 8(sp)                      \n"
    "    addi  sp, sp, 32                     \n"
    "    mret                                 \n");

static volatile uint64_t scratch_mem[8];

// Slow, uncached peripheral register: a load from it keeps the head of the
// scoreboard busy for many cycles while younger instructions complete. (A
// divide does not work for this: the serial divider blocks the issue of CSR
// and control-flow instructions until it is done.)
#define SLOW_REG ((volatile uint32_t *)((uintptr_t)&__base_regs + CHESHIRE_RTC_FREQ_REG_OFFSET))

// Scenario A: CSR read on port 0, indirect jump on port 1. Port 1 is never
// acknowledged after a CSR instruction. Note: in the current CVA6 this pair
// never reaches commit together, as a pending CSR op keeps the CSR buffer busy
// and blocks the issue of all FLU instructions (jumps included) until it
// retires; the scenario is kept as coverage. FENCE (scenario B) is also
// fu == CSR and does reach commit together with the jump.
static void scenario_csr(void) {
    asm volatile("la    t1, 1f              \n"
                 "lw    a0, 0(%0)           \n" // slow load: commit stalls here
                 "csrr  t0, mscratch        \n"
                 "jr    t1                  \n"
                 "nop                       \n"
                 "nop                       \n"
                 ".balign 4                 \n"
                 "1:                        \n"
                 ".word 0x00000017          \n" // lpad 0
                 :
                 : "r"(SLOW_REG)
                 : "t0", "t1", "a0", "memory");
}

// Scenario B: FENCE (fu == CSR) on port 0 waiting for the store buffer to
// drain while the indirect jump is ready on port 1; after the fence, the jump
// also sits on port 0 while the core is halted for the D$ flush.
static void scenario_fence(void) {
    asm volatile("la    t1, 1f              \n"
                 "sd    zero,  0(%0)        \n"
                 "sd    zero,  8(%0)        \n"
                 "sd    zero, 16(%0)        \n"
                 "sd    zero, 24(%0)        \n"
                 "fence                     \n"
                 "jr    t1                  \n"
                 "nop                       \n"
                 "nop                       \n"
                 ".balign 4                 \n"
                 "1:                        \n"
                 ".word 0x00000017          \n" // lpad 0
                 :
                 : "r"(scratch_mem)
                 : "t1", "memory");
}

// Scenario C (LPL): x7 holds label 0x22. A CSR access that faults (unknown CSR)
// sits on port 0 and `lui t2, 0x11` on port 1. The CSR exception is raised by
// the commit stage, so neither instruction retires and the handler resumes
// after the lui: x7 must still be 0x22 and `lpad 0x22` must pass.
static void scenario_lpl(void) {
    asm volatile("la    t0, 2f              \n"
                 "sd    t0, 0(%1)           \n" // lp_resume = 2f
                 "lui   t2, 0x22            \n" // x7 = label 0x22
                 "la    t1, 1f              \n"
                 "lw    a0, 0(%0)           \n" // slow load: commit stalls here
                 "csrr  t0, 0x8ff           \n" // unimplemented CSR: illegal instr
                 "lui   t2, 0x11            \n" // squashed, must not reach LPL
                 "2:                        \n"
                 "jr    t1                  \n"
                 "nop                       \n"
                 "nop                       \n"
                 ".balign 4                 \n"
                 "1:                        \n"
                 ".word 0x00022017          \n" // lpad 0x22
                 :
                 : "r"(SLOW_REG), "r"(&lp_resume)
                 : "t0", "t1", "t2", "a0", "memory");
}

static inline void lp_enable(void) {
    asm volatile("csrs %0, %1" : : "i"(CSR_MSECCFG), "r"(MSECCFG_MLPE) : "memory");
}

static inline void lp_disable(void) {
    asm volatile("csrc %0, %1" : : "i"(CSR_MSECCFG), "r"(MSECCFG_MLPE) : "memory");
}

// Direct calls only (a call through a function pointer would itself need an
// lpad at the callee); `ret` uses rs1 = ra and is exempt from the check.
#define RUN(fn)                                                                                    \
    ({                                                                                             \
        uint64_t before = lp_trap_count;                                                           \
        lp_enable();                                                                               \
        fn();                                                                                      \
        lp_disable();                                                                              \
        lp_trap_count - before;                                                                    \
    })

int main(void) {
    uint32_t rtc_freq = *reg32(&__base_regs, CHESHIRE_RTC_FREQ_REG_OFFSET);
    uint64_t reset_freq = clint_get_core_freq(rtc_freq, 2500);
    uart_init(&__base_uart, reset_freq, __BOOT_BAUDRATE);

    asm volatile("csrw mtvec, %0" : : "r"(lp_trap_handler) : "memory");

    uint64_t n_csr = 0, n_fence = 0, n_lpl = 0;
    // Run each scenario a few times: cache misses on the first iteration change
    // the timing of the commit pairs.
    for (int i = 0; i < ITERATIONS; i++) {
        n_csr += RUN(scenario_csr);
        n_fence += RUN(scenario_fence);
        n_lpl += RUN(scenario_lpl);
    }

    int fail = lp_trap_count || lp_bad_trap_count || lp_resume_count != ITERATIONS;

    printf("[zicfilp_commit_elp] spurious sw-check traps: csr=%d fence=%d lpl=%d\n", (int)n_csr,
           (int)n_fence, (int)n_lpl);
    if (lp_trap_count)
        printf("[zicfilp_commit_elp] last sw-check mepc=0x%lx mtval=0x%lx\n", lp_last_mepc,
               lp_last_mtval);
    printf("[zicfilp_commit_elp] illegal-csr traps: %d (expected %d), unexpected traps: %d\n",
           (int)lp_resume_count, ITERATIONS, (int)lp_bad_trap_count);
    printf("[zicfilp_commit_elp] %s\n", fail ? "FAIL" : "PASS");
    uart_write_flush(&__base_uart);

    return fail;
}
