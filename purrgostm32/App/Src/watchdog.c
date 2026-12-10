/*
 * IWDG, см. watchdog.h.
 */
#include "watchdog.h"

#include <stdbool.h>

#include "iwdg.h"
#include "log.h"
#include "main.h"

void purrgo_iwdg_note_reset(uint32_t rcc_csr)
{
  if ((rcc_csr & RCC_CSR_IWDGRSTF) != 0U)
  {
    purrgo_log("IWDG: previous reset was by the watchdog");
  }
}

#if PURRGO_IWDG_ENABLED

#define IWDG_LSI_HZ 32000U
#define IWDG_PRESC  256U
/* Таймаут = (reload + 1) * 256 / 32000 с: 125 отсчётов на секунду, 32 с - предел (reload 3999 из 4095). */
#define IWDG_RELOAD ((((uint32_t)PURRGO_STAGE8_IWDG_S * IWDG_LSI_HZ) / IWDG_PRESC) - 1U)

static bool s_started;

void purrgo_iwdg_start(void)
{
  hiwdg.Instance = IWDG;
  hiwdg.Init.Prescaler = IWDG_PRESCALER_256;
  hiwdg.Init.Window = IWDG_WINDOW_DISABLE;
  hiwdg.Init.Reload = IWDG_RELOAD;
  hiwdg.Init.EWI = IWDG_EWI_DISABLE;
  if (HAL_IWDG_Init(&hiwdg) != HAL_OK)
  {
    purrgo_log("IWDG: init failed, watchdog is not running");
    return;
  }
  s_started = true;
  /* Option byte IWDG_STOP = 0 замораживает счётчик в Stop: часть защиты (сон без пробуждения) пропадает. Заводское значение 1. */
  const bool runs_in_stop = (FLASH->OPTR & FLASH_OPTR_IWDG_STOP) != 0U;

  purrgo_log("IWDG: started, timeout %u s (reload %lu, prescaler 256), counter %s in Stop, wake cap %lu ms",
             (unsigned)PURRGO_STAGE8_IWDG_S, (unsigned long)IWDG_RELOAD, runs_in_stop ? "runs" : "FROZEN",
             (unsigned long)((uint32_t)PURRGO_STAGE8_IWDG_S * 500U));
  if (!runs_in_stop)
  {
    purrgo_log("IWDG: WARNING option byte IWDG_STOP freezes the counter in Stop, set it to 1 (Plan.md 8.2)");
  }
}

void purrgo_iwdg_refresh(void)
{
  if (s_started)
  {
    (void)HAL_IWDG_Refresh(&hiwdg);
  }
}

#else /* PURRGO_STAGE8_IWDG_S == 0 */

void purrgo_iwdg_start(void)
{
  purrgo_log("IWDG: not started");
}

void purrgo_iwdg_refresh(void)
{
}

#endif
