// Copyright Fondazione Chips-IT.
// Licensed under the Apache License, Version 2.0, see LICENSE for details.
// SPDX-License-Identifier: Apache-2.0
//
// Zicfiss: ssp[2:0] are read-only zero on RV64.

#include <stdint.h>
#include "regs/cheshire.h"
#include "params.h"
#include "util.h"
#include "printf.h"

static uint64_t ssp_read(void) {
    uint64_t v;
    asm volatile("csrr %0, 0x011" : "=r"(v));
    return v;
}

static uint64_t ssrdp(void) {
    uint64_t v;
    asm volatile("li t0, 0; .word 0xCDC042F3; mv %0, t0" : "=r"(v) : : "t0");
    return v;
}

static int check(const char *what, uint64_t got, uint64_t exp) {
    if (got == exp) return 0;
    printf("[ssp_ro] %s: got %lx exp %lx\n", what, got, exp);
    return 1;
}

int main(void) {
    int fail = 0;
    uint64_t old;

    asm volatile("csrw 0x011, %0" : : "r"(0x80008007ull));
    fail |= check("csrw 0x80008007", ssp_read(), 0x80008000ull);

    asm volatile("csrw 0x011, %0" : : "r"(0x8000800cull));
    fail |= check("csrw 0x8000800c", ssp_read(), 0x80008008ull);

    asm volatile("csrs 0x011, %0" : : "r"(0x7ull));
    fail |= check("csrs 0x7", ssp_read(), 0x80008008ull);

    asm volatile("csrrw %0, 0x011, %1" : "=r"(old) : "r"(0xffffffffffffffffull));
    fail |= check("csrrw old", old, 0x80008008ull);
    fail |= check("csrrw all ones", ssp_read(), 0xfffffffffffffff8ull);

    asm volatile("csrw 0x011, %0" : : "r"(0x80009005ull));
    asm volatile("csrw 0xCA0, %0" : : "r"(1)); // test mode: ssrdp active in M
    fail |= check("ssrdp", ssrdp(), 0x80009000ull);
    asm volatile("csrw 0xCA0, zero");

    printf("[ssp_ro] %s\n", fail ? "FAIL" : "PASS");
    return fail;
}
