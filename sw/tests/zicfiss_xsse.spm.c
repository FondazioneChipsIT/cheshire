// Copyright Fondazione Chips-IT.
// Licensed under the Apache License, Version 2.0, see LICENSE for details.
// SPDX-License-Identifier: Apache-2.0
//
// Zicfiss: xSSE per privilege mode. ssrdp returns ssp when shadow stacks are
// active and 0 (Zimop) otherwise. Expected:
//   M: test mode   S: menvcfg   VS: menvcfg & henvcfg
//   U: menvcfg & senvcfg   VU: menvcfg & henvcfg & senvcfg

#include <stdint.h>
#include "regs/cheshire.h"
#include "params.h"
#include "util.h"
#include "printf.h"

#define SSP_VAL 0x80008000ull
#define SSE_BIT 0x8

volatile uint64_t probe_val, probe_cause, probe_resume;

// ecall from the probed mode: record t0 and mcause, go back to M-mode at probe_resume
void xsse_handler(void);
asm(".section .text                           \n"
    ".balign 4                                \n"
    ".global xsse_handler                     \n"
    "xsse_handler:                            \n"
    "    la    t1, probe_val                  \n"
    "    sd    t0, 0(t1)                      \n"
    "    csrr  t0, mcause                     \n"
    "    la    t1, probe_cause                \n"
    "    sd    t0, 0(t1)                      \n"
    "    li    t0, 0x1800                     \n"
    "    csrs  mstatus, t0                    \n" // MPP = M
    "    li    t0, 1                          \n"
    "    slli  t0, t0, 39                     \n"
    "    csrc  mstatus, t0                    \n" // MPV = 0
    "    la    t1, probe_resume               \n"
    "    ld    t0, 0(t1)                      \n"
    "    csrw  mepc, t0                       \n"
    "    mret                                 \n");

// Run `ssrdp t0; ecall` in mode (mpp, mpv) and return t0
static uint64_t probe(uint64_t mpp, uint64_t mpv) {
    asm volatile("la    t0, 2f              \n"
                 "sd    t0, 0(%0)           \n"
                 "li    t0, 0x1800          \n"
                 "csrc  mstatus, t0         \n"
                 "slli  t1, %1, 11          \n"
                 "csrs  mstatus, t1         \n"
                 "li    t0, 1               \n"
                 "slli  t0, t0, 39          \n"
                 "csrc  mstatus, t0         \n"
                 "slli  t1, %2, 39          \n"
                 "csrs  mstatus, t1         \n"
                 "la    t0, 1f              \n"
                 "csrw  mepc, t0            \n"
                 "mret                      \n"
                 ".balign 4                 \n"
                 "1: .word 0xCDC042F3       \n" // ssrdp t0
                 "ecall                     \n"
                 "2:                        \n"
                 :
                 : "r"(&probe_resume), "r"(mpp), "r"(mpv)
                 : "t0", "t1", "memory");
    return probe_val;
}

static uint64_t ssrdp_m(void) {
    uint64_t v;
    asm volatile("li t0, 0; .word 0xCDC042F3; mv %0, t0" : "=r"(v) : : "t0");
    return v;
}

#define SET_SSE(csr, on)                                                                           \
    do {                                                                                           \
        if (on) asm volatile("csrs " #csr ", %0" : : "r"(SSE_BIT));                                \
        else asm volatile("csrc " #csr ", %0" : : "r"(SSE_BIT));                                   \
    } while (0)

int main(void) {
    asm volatile("csrw mtvec, %0" : : "r"(xsse_handler) : "memory");
    asm volatile("csrw 0x011, %0" : : "r"(SSP_VAL)); // ssp

    int fail = 0;

    // M-mode: only the (non standard) test mode enables shadow stacks
    asm volatile("csrw 0xCA0, zero");
    uint64_t m0 = ssrdp_m();
    asm volatile("csrw 0xCA0, %0" : : "r"(1));
    uint64_t m1 = ssrdp_m();
    asm volatile("csrw 0xCA0, zero");
    if (m0 != 0 || m1 != SSP_VAL) {
        printf("[xsse] M: testmode=0 -> %lx, testmode=1 -> %lx\n", m0, m1);
        fail = 1;
    }

    static const struct {
        const char *name;
        uint64_t mpp, mpv;
    } modes[] = {{"S", 1, 0}, {"VS", 1, 1}, {"U", 0, 0}, {"VU", 0, 1}};

    for (int cfg = 0; cfg < 8; cfg++) {
        int me = cfg & 1, he = (cfg >> 1) & 1, se = (cfg >> 2) & 1;
        SET_SSE(0x30A, me); // menvcfg
        SET_SSE(0x60A, he); // henvcfg
        SET_SSE(0x10A, se); // senvcfg
        int exp[4] = {me, me && he, me && se, me && he && se};
        for (int m = 0; m < 4; m++) {
            uint64_t v = probe(modes[m].mpp, modes[m].mpv);
            uint64_t want = exp[m] ? SSP_VAL : 0;
            if (v != want) {
                printf("[xsse] %s menv=%d henv=%d senv=%d: ssrdp=%lx exp=%lx (mcause=%d)\n",
                       modes[m].name, me, he, se, v, want, (int)probe_cause);
                fail = 1;
            }
        }
    }

    printf("[xsse] %s\n", fail ? "FAIL" : "PASS");
    return fail;
}
