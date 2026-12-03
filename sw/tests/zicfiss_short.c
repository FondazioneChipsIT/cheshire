// Copyright Fondazione Chips-IT.
// Licensed under the Apache License, Version 2.0, see LICENSE for details.
// SPDX-License-Identifier: Apache-2.0
//
// Lorenzo Ridolfi <lorenzo.ridolfi@chips.it>

// This is a bare-metal test intended to verify the correct
// functioning of the Shadow Stack RISC-V extension on CVA6 CPU.
// The test executes in Machine mode and the CPU is extended
// with a custom Shadow Stack test mode CSR at address 0xCA0
// which can be enabled only in machine mode (supposed to be
// trusted) by writing the value 1 in that CSR. Once the SS
// test mode is enabled, the test verifies the correct execution
// of the single Shadow Stack instructions by issueing a
// sequence of Shadow Stack Push instructions.
// In parallel a "golden model" of the Shadow Stack pointer
// is updated and then the orginal content of the link register
// is compared with the value written on the Shadow Stack by
// the Shadow Stack Push instructions adn the updated
// Shadow Stack pointer. The Shadow Stack Pointer
// is verified by using the Shadow Stack pointer read instruction.
// Then a sequence of Shadow Stack Pop Check instructions is executed.
// Also the compressed version of the instrction is verified.

#include "regs/cheshire.h"
#include "dif/clint.h"
#include "dif/uart.h"
#include "params.h"
#include "util.h"
#include "printf.h"

#define CSR_SSP 0x011
#define CSR_HENVCFG 0x60A
#define CSR_MENVCFG 0x30A
#define CSR_SENVCFG 0x10A
#define LR_BASE 0x80008580
#define CSR_SSTE 0xCA0
#define MSTATUS_MPP 0x00001800

int main(void) {

    uint32_t rtc_freq = *reg32(&__base_regs, CHESHIRE_RTC_FREQ_REG_OFFSET);
    uint64_t reset_freq = clint_get_core_freq(rtc_freq, 2500);
    uart_init(&__base_uart, reset_freq, __BOOT_BAUDRATE);

    // define Shadow Stack base addr
    // to test the ISA ext. is in a random data location
    uint64_t *ssp = (long int *)0x800084e0;

    // Number of iteration of Shadow Stack writes
    uint32_t ssp_iter = 4;

    // emulate link register content
    uint64_t lr_content[ssp_iter];
    for (int i = 0; i < ssp_iter; i++) lr_content[i] = LR_BASE + i * 4;

    *ssp = 0xbaadc0de;

    // Enable Shadow Stack test mode
    asm volatile("csrw %0, %1" : : "i"(CSR_SSTE), "r"(1) : "memory");

    // Menv SS enable
    asm volatile("csrw %0, %1" : : "i"(CSR_MENVCFG), "r"(8) : "memory");

    // HENV SS enable
    asm volatile("csrw %0, %1" : : "i"(CSR_HENVCFG), "r"(8) : "memory");

    // SENV SS enable
    asm volatile("csrw %0, %1" : : "i"(CSR_SENVCFG), "r"(8) : "memory");

    // Set the machine status register (mstatus) for Supervisor Mode
    unsigned long mstatus;
    asm volatile("csrr %0, mstatus" : "=r"(mstatus)); // Read mstatus
    mstatus &= ~MSTATUS_MPP;                          // Clear MPP (Machine Previous Privilege)
    mstatus |= (1 << 11);                             // Set MPP to 01 (Supervisor Mode)
    asm volatile("csrw mstatus, %0" ::"r"(mstatus));  // Write back to mstatus

    // Variable to read the link register
    // uint64_t lr;
    uint64_t *ssprd_check;

    // Write shadow stack pointer CSR
    asm volatile("csrw %0, %1" : : "i"(CSR_SSP), "r"(ssp) : "memory");

    for (int i = 0; i < 500; i++) asm volatile("nop\n");

    // Read Shadow Stack pointer in t0
    asm volatile(".word 0xCDC042F3");
    for (int i = 0; i < 20; i++) asm volatile("nop\n");

    // Copy Shadow Stack pointer in variable
    asm volatile("mv %0, t0\n" //
                 : "=r"(ssprd_check)
                 :
                 :);

    // Check Shadow Stack pointer read
    if (ssprd_check != ssp) {
        printf("1\n\r");
        return 1;
    }

    for (uint32_t i = 0; i < ssp_iter; i++) {

        // Update shadow stack pointer in parallel
        ssp--;
        asm volatile("csrr %0, mstatus" : "=r"(mstatus)); // Read mstatus
        // load lr content in x1 to check
        asm volatile("ld x1, %0\n" : : "m"(lr_content[i]));

        // Execute a Shadow Stack Push instruction
        asm volatile(".half 0x6081");

        // Read Shadow Stack pointer in t0
        asm volatile(".word 0xCDC042F3");

        // Copy Shadow Stack pointer in variable
        asm volatile("mv %0, t0\n" //
                     : "=r"(ssprd_check)
                     :
                     :);

        if (ssp != ssprd_check || lr_content[i] != *ssp) {
            printf("2\n\r");
            return 2;
        }
    }

    for (int i = 0; i < ssp_iter; i++) {
        asm volatile("ld x5, %0\n" : : "m"(lr_content[ssp_iter - i - 1]));
        asm volatile("csrr %0, mstatus" : "=r"(mstatus)); // Read mstatus
        // Shadow Stack pop check
        asm volatile(".half 0x6281");

        for (int j = 0; j < 50; j++) asm volatile("nop\n");

        ssp++;

        // Shadow stack pointer read in t0
        asm volatile(".word 0xCDC042F3");

        // Copy Shadow Stack pointer in variable
        asm volatile("mv %0, t0\n" //
                     : "=r"(ssprd_check)
                     :
                     :);

        // Check Shadow stack pointer
        if (ssp != ssprd_check) {
            printf("3\n\r");
            return 3;
        }
    }

    for (uint32_t i = 0; i < ssp_iter; i++) {

        // Update shadow stack pointer in parallel
        ssp--;

        // load lr content in x1 to check
        asm volatile("ld x1, %0\n" : : "m"(lr_content[i]));
        asm volatile("csrr %0, mstatus" : "=r"(mstatus)); // Read mstatus
        // Execute a Shadow Stack Push instruction
        asm volatile(".word 0xCE104073");

        // Read Shadow Stack pointer in t0
        asm volatile(".word 0xCDC042F3");

        // Copy Shadow Stack pointer in variable
        asm volatile("mv %0, t0\n" //
                     : "=r"(ssprd_check)
                     :
                     :);


        if (ssp != ssprd_check || lr_content[i] != *ssp) {
            printf("4\n\r");
            return 4;
        }
    }
    //------------------------------------------------------
    for (int i = 0; i < ssp_iter; i++) {
        asm volatile("ld x1, %0\n" : : "m"(lr_content[ssp_iter - i - 1]));

        // Shadow stack pointer read in t0
        asm volatile(".word 0xCDC042F3");

        // Copy Shadow Stack pointer in variable
        asm volatile("mv %0, t0\n" //
                     : "=r"(ssprd_check)
                     :
                     :);
        asm volatile("csrr %0, mstatus" : "=r"(mstatus)); // Read mstatus
        // Shadow Stack pop check
        asm volatile(".word 0xCDC0C073");
        for (int j = 0; j < 50; j++) asm volatile("nop\n");

        ssp++;

        // Shadow stack pointer read in t0
        asm volatile(".word 0xCDC042F3");

        // Copy Shadow Stack pointer in variable
        asm volatile("mv %0, t0\n" //
                     : "=r"(ssprd_check)
                     :
                     :);

        if (ssp != ssprd_check) {
            printf("5\n\r");
            return 5;
        }
    }

    //---------------------------------- Test x5 as link register
    //---------------------------------------------------//
    for (int i = 0; i < ssp_iter; i++) {
        // Update shadow stack pointer in parallel
        ssp--;

        // load lr content in x1 to check
        asm volatile("ld x5, %0\n" : : "m"(lr_content[i]));
        asm volatile("csrr %0, mstatus" : "=r"(mstatus)); // Read mstatus
        // Shadow stack push with x5 as link register
        asm volatile(".word 0xCE504073");

        // Read Shadow Stack pointer in t0
        asm volatile(".word 0xCDC042F3");

        // Copy Shadow Stack pointer in variable
        asm volatile("mv %0, t0\n" //
                     : "=r"(ssprd_check)
                     :
                     :);

        // Check Shadow astack pointer and content of the link register
        if (ssp != ssprd_check || lr_content[i] != *ssp) {
            printf("6\n\r");
            return 6;
        }
    }

    for (int i = 0; i < ssp_iter; i++) {
        asm volatile("ld x5, %0\n" : : "m"(lr_content[ssp_iter - i - 1]));
        asm volatile("csrr %0, mstatus" : "=r"(mstatus)); // Read mstatus
        // Shadow Stack pop check in x5
        asm volatile(".word 0xCDC2C073");

        for (int j = 0; j < 50; j++) asm volatile("nop\n");

        ssp++;

        // Shadow stack pointer read in t0
        asm volatile(".word 0xCDC042F3");

        // Copy Shadow Stack pointer in variable
        asm volatile("mv %0, t0\n" //
                     : "=r"(ssprd_check)
                     :
                     :);

        if (ssp != ssprd_check) {
            printf("7\n\r");
            return 7;
        }
    }

    //asm volatile("csrr 0xc01"); // Read csrtime
    //asm volatile("rdtime %0");
    asm volatile("csrr %0, 0xc01" : "=r"(mstatus)); // Read mstatus

    printf("Ok\n\r");
    return 0;
}