/*
 * Дамп тактирования перед Stop 2. См. clkdump.h.
 */
#include "clkdump.h"

#if PURRGO_DUMP_CLK

#include "main.h"
#include "log.h"

#include <string.h>

typedef struct
{
    uint32_t cr, ccipr1, ccipr2, ccipr3;
    uint32_t ahb1enr, ahb2enr1, ahb2enr2, ahb3enr;
    uint32_t apb1enr1, apb1enr2, apb2enr, apb3enr;
    uint32_t pwr_cr1, pwr_vosr, pwr_svmcr;
} clk_snap_t;

static clk_snap_t s_snap;               /* последний снимок перед сном */
static clk_snap_t s_printed;            /* последний напечатанный */
static volatile uint8_t s_snap_valid;
static uint8_t s_printed_valid;

void purrgo_clkdump_snapshot(void)
{
    s_snap.cr       = RCC->CR;
    s_snap.ccipr1   = RCC->CCIPR1;
    s_snap.ccipr2   = RCC->CCIPR2;
    s_snap.ccipr3   = RCC->CCIPR3;
    s_snap.ahb1enr  = RCC->AHB1ENR;
    s_snap.ahb2enr1 = RCC->AHB2ENR1;
    s_snap.ahb2enr2 = RCC->AHB2ENR2;
    s_snap.ahb3enr  = RCC->AHB3ENR;
    s_snap.apb1enr1 = RCC->APB1ENR1;
    s_snap.apb1enr2 = RCC->APB1ENR2;
    s_snap.apb2enr  = RCC->APB2ENR;
    s_snap.apb3enr  = RCC->APB3ENR;
    s_snap.pwr_cr1  = PWR->CR1;
    s_snap.pwr_vosr  = PWR->VOSR;
    s_snap.pwr_svmcr = PWR->SVMCR;
    s_snap_valid = 1U;
}

void purrgo_clkdump_report(void)
{
    if (!s_snap_valid)
    {
        return;
    }

    __disable_irq();
    const clk_snap_t c = s_snap;        /* копия: прерывание не успеет её перезаписать */
    __enable_irq();

    if (s_printed_valid && (memcmp(&c, &s_printed, sizeof c) == 0))
    {
        return;
    }
    s_printed = c;
    s_printed_valid = 1U;

#define L(x) ((unsigned long)(x))
    purrgo_log("CLK pre-stop: CR=%08lX CCIPR1=%08lX CCIPR2=%08lX CCIPR3=%08lX", L(c.cr), L(c.ccipr1), L(c.ccipr2),
               L(c.ccipr3));
    purrgo_log("CLK pre-stop: AHB1=%08lX AHB2_1=%08lX AHB2_2=%08lX AHB3=%08lX", L(c.ahb1enr), L(c.ahb2enr1),
               L(c.ahb2enr2), L(c.ahb3enr));
    purrgo_log("CLK pre-stop: APB1_1=%08lX APB1_2=%08lX APB2=%08lX APB3=%08lX", L(c.apb1enr1), L(c.apb1enr2),
               L(c.apb2enr), L(c.apb3enr));
    purrgo_log("CLK pre-stop: PWR_CR1=%08lX VOSR=%08lX SVMCR=%08lX", L(c.pwr_cr1), L(c.pwr_vosr), L(c.pwr_svmcr));
#undef L
}

#endif /* PURRGO_DUMP_CLK */
