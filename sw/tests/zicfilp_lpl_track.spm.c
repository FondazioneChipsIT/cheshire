// Copyright Fondazione Chips-IT.
// Licensed under the Apache License, Version 2.0, see LICENSE for details.
// SPDX-License-Identifier: Apache-2.0
//
// Zicfilp: the landing pad label check must use the current value of x7.
// CVA6 does not read x7 but tracks a shadow copy (LPL) from committed
// instructions with rd == 7, using sbe.result. Each case below makes LPL and
// x7 disagree, then jumps (jr t1) to an lpad.
//
// Labels differ in x7[19:12], so the cases also work with a check that only
// compares the low label bits.

#include "regs/cheshire.h"
#include "dif/clint.h"
#include "dif/uart.h"
#include "params.h"
#include "util.h"
#include "printf.h"

#define CSR_MSECCFG 0x747
#define MSECCFG_MLPE (1 << 10)

volatile uint64_t lp_trap_count = 0;
volatile uint64_t lp_bad_trap_count = 0;
static volatile uint64_t amo_word = 0;

// Software check: count, clear MPELP, return to the faulting lpad (which then
// executes as a nop). Anything else: count as unexpected, skip 4 bytes.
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
    "    beq   t0, t1, 1f                     \n"
    "    la    t0, lp_bad_trap_count          \n"
    "    ld    t1, 0(t0)                      \n"
    "    addi  t1, t1, 1                      \n"
    "    sd    t1, 0(t0)                      \n"
    "    csrr  t0, mepc                       \n"
    "    addi  t0, t0, 4                      \n"
    "    csrw  mepc, t0                       \n"
    "    j     2f                             \n"
    "1:                                       \n"
    "    la    t0, lp_trap_count              \n"
    "    ld    t1, 0(t0)                      \n"
    "    addi  t1, t1, 1                      \n"
    "    sd    t1, 0(t0)                      \n"
    "2:                                       \n"
    "    li    t0, 1                          \n"
    "    slli  t0, t0, 41                     \n" // mstatus.MPELP
    "    csrc  mstatus, t0                    \n"
    "    ld    t0, 0(sp)                      \n"
    "    ld    t1, 8(sp)                      \n"
    "    addi  sp, sp, 32                     \n"
    "    mret                                 \n");

#define JR_TO_LPAD(label_word)                                                                     \
    "la    t1, 9f              \n"                                                                 \
    "jr    t1                  \n"                                                                 \
    "nop                       \n"                                                                 \
    ".balign 4                 \n"                                                                 \
    "9:                        \n"                                                                 \
    ".word " label_word "      \n"

// 1) x7 written while landing pads are disabled is not tracked.
//    x7 = 0x31000, LPL stays 0x30000 -> lpad 0x31 traps.
static void case_lpe_off(void) {
    asm volatile("csrs  0x747, %0          \n"
                 "lui   t2, 0x30           \n" // tracked: LPL = 0x30000
                 "csrc  0x747, %0          \n"
                 "lui   t2, 0x31           \n" // LPE off: not tracked
                 "csrs  0x747, %0          \n"
                 JR_TO_LPAD("0x00031017")      // lpad 0x31
                 "csrc  0x747, %0          \n"
                 :
                 : "r"(MSECCFG_MLPE)
                 : "t1", "t2", "memory");
}

// 2) CSR read into x7: sbe.result is the CSR write operand (rs1 = x0 -> 0),
//    x7 gets the CSR value. x7 = 0x41000, LPL = 0 -> lpad 0x41 traps.
static void case_csr(void) {
    asm volatile("csrw  mscratch, %1       \n"
                 "csrs  0x747, %0          \n"
                 "lui   t2, 0x40           \n" // LPL = 0x40000
                 "csrr  t2, mscratch       \n" // x7 = 0x41000, LPL = 0
                 JR_TO_LPAD("0x00041017")      // lpad 0x41
                 "csrc  0x747, %0          \n"
                 :
                 : "r"(MSECCFG_MLPE), "r"(0x41000)
                 : "t1", "t2", "memory");
}

// 3) FP destination f7 has rd == 7 too. x7 = 0x50000, LPL = 0x51000 ->
//    lpad 0x50 traps.
static void case_fpr(void) {
    asm volatile("csrs  0x747, %0          \n"
                 "lui   t2, 0x50           \n" // x7 = LPL = 0x50000
                 "fmv.d.x ft7, %1          \n" // f7 = 0x51000 -> LPL = 0x51000
                 JR_TO_LPAD("0x00050017")      // lpad 0x50
                 "csrc  0x747, %0          \n"
                 :
                 : "r"(MSECCFG_MLPE), "r"(0x51000)
                 : "t1", "t2", "ft7", "memory");
}

// 4) jalr with rd = x7: the ELP branch has priority, LPL is not updated.
//    x7 = return address (x7[19:12] = 0x01 here), LPL stays 0x60000 ->
//    lpad 0x60 SHOULD trap but passes.
static void case_jalr_rd7(void) {
    asm volatile("csrs  0x747, %0          \n"
                 "lui   t2, 0x60           \n" // x7 = LPL = 0x60000
                 "la    t1, 8f             \n"
                 "jalr  t2, 0(t1)          \n" // x7 = pc + 4
                 ".balign 4                \n"
                 "8:                       \n"
                 ".word 0x00000017         \n" // lpad 0 (label not checked)
                 JR_TO_LPAD("0x00060017")      // lpad 0x60
                 "csrc  0x747, %0          \n"
                 :
                 : "r"(MSECCFG_MLPE)
                 : "t1", "t2", "memory");
}

// 5) AMO into x7: x7 gets the old memory value (0x72000), sbe.result is
//    whatever the store path put there (rs2 = 0x71000?) -> lpad 0x72 traps.
static void case_amo(void) {
    amo_word = 0x72000;
    asm volatile("csrs  0x747, %0          \n"
                 "lui   t2, 0x70           \n" // x7 = LPL = 0x70000
                 "amoswap.d t2, %1, (%2)   \n" // x7 = 0x72000
                 JR_TO_LPAD("0x00072017")      // lpad 0x72
                 "csrc  0x747, %0          \n"
                 :
                 : "r"(MSECCFG_MLPE), "r"(0x71000), "r"(&amo_word)
                 : "t1", "t2", "memory");
}

// 6) Same-cycle forwarding: jalr t2 on port 0 writes x7 = return address and
//    its target lpad (label = return address[31:12]) commits on port 1 in the
//    same cycle. The fence in front holds the jalr at port 0 (D$ flush halt)
//    until the lpad is ready. FWD_LABEL must be the 4 KiB page of the code
//    (checked at run time, adjust if the layout changes).
#define FWD_LABEL 0x10000
#define STR_(x) #x
#define STR(x) STR_(x)
static volatile uint64_t scratch_mem[4];
static void case_jalr_fwd(void) {
    asm volatile("csrs  0x747, %0          \n"
                 "la    t1, 8f             \n"
                 "sd    zero, 0(%1)        \n"
                 "sd    zero, 8(%1)        \n"
                 "fence                    \n"
                 "jalr  t2, 0(t1)          \n"
                 ".balign 4                \n"
                 "8:                       \n"
                 ".word (" STR(FWD_LABEL) " << 12) | 0x17 \n" // lpad FWD_LABEL
                 "csrc  0x747, %0          \n"
                 :
                 : "r"(MSECCFG_MLPE), "r"(scratch_mem)
                 : "t1", "t2", "memory");
}

#define RUN(fn)                                                                                    \
    ({                                                                                             \
        uint64_t before = lp_trap_count;                                                           \
        fn();                                                                                      \
        (int)(lp_trap_count - before);                                                             \
    })

int main(void) {
    uint32_t rtc_freq = *reg32(&__base_regs, CHESHIRE_RTC_FREQ_REG_OFFSET);
    uint64_t reset_freq = clint_get_core_freq(rtc_freq, 2500);
    uart_init(&__base_uart, reset_freq, __BOOT_BAUDRATE);

    asm volatile("csrw mtvec, %0" : : "r"(lp_trap_handler) : "memory");

    int n1 = RUN(case_lpe_off);
    int n2 = RUN(case_csr);
    int n3 = RUN(case_fpr);
    int n4 = RUN(case_jalr_rd7);
    int n5 = RUN(case_amo);
    int n6 = RUN(case_jalr_fwd);
    int fwd_page_ok = ((uintptr_t)case_jalr_fwd >> 12) == FWD_LABEL;

    // expected (correct core): 0 0 0 1 0 0
    printf("[lpl] lpe_off=%d csr=%d fpr=%d jalr_rd7=%d amo=%d jalr_fwd=%d (expected 0 0 0 1 0 0), "
           "bad=%d\n",
           n1, n2, n3, n4, n5, n6, (int)lp_bad_trap_count);
    if (!fwd_page_ok) printf("[lpl] case_jalr_fwd not in page FWD_LABEL: adjust it\n");
    int fail = n1 || n2 || n3 || n4 != 1 || n5 || n6 || lp_bad_trap_count || !fwd_page_ok;
    printf("[lpl] %s\n", fail ? "FAIL" : "PASS");
    uart_write_flush(&__base_uart);
    return fail;
}
