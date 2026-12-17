/*
 * IWDG, см. watchdog.h.
 */
#include "watchdog.h"

#include <stdbool.h>

#include "iwdg.h"
#include "log.h"
#include "main.h"
#include "reset_guard.h"
#include "swd_gate.h"
#include "timebase.h"

#if PURRGO_IWDG_ENABLED

#define IWDG_LSI_HZ 32000U
#define IWDG_PRESC  256U
/* Таймаут = (reload + 1) * 256 / 32000 с: 125 отсчётов на секунду, 32 с - предел (reload 3999 из 4095). */
#define IWDG_RELOAD ((((uint32_t)PURRGO_IWDG_TIMEOUT_S * IWDG_LSI_HZ) / IWDG_PRESC) - 1U)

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
             (unsigned)PURRGO_IWDG_TIMEOUT_S, (unsigned long)IWDG_RELOAD, runs_in_stop ? "runs" : "FROZEN",
             (unsigned long)((uint32_t)PURRGO_IWDG_TIMEOUT_S * 500U));
  if (!runs_in_stop)
  {
    purrgo_log("IWDG: WARNING option byte IWDG_STOP freezes the counter in Stop, set it to 1 (docs/power.md)");
  }
}

void purrgo_iwdg_refresh(void)
{
  if (s_started)
  {
    (void)HAL_IWDG_Refresh(&hiwdg);
  }
}

#else /* PURRGO_IWDG_TIMEOUT_S == 0 */

void purrgo_iwdg_start(void)
{
  purrgo_log("IWDG: not started");
}

void purrgo_iwdg_refresh(void)
{
}

#endif

/* ------------------------- внедрение отказов (watchdog.h) ------------------------- */

#if (PURRGO_FI) != (PURRGO_FI_NONE)

void purrgo_fi_service(uint32_t now_ms)
{
  static bool s_armed;
  static bool s_done;
  static uint32_t s_t0;

  if (s_done)
  {
    return;
  }
  if (!s_armed)
  {
    s_armed = true;
    s_t0 = now_ms;
    purrgo_log("FI: mode %d armed, fires in %u s", (int)(PURRGO_FI), (unsigned)(PURRGO_FI_DELAY_S));
    return;
  }
  if ((uint32_t)(now_ms - s_t0) < ((uint32_t)(PURRGO_FI_DELAY_S) * 1000U))
  {
    return;
  }
  s_done = true;

#if (PURRGO_FI) == (PURRGO_FI_HANG)
  purrgo_log("FI: HANG, expect IWDG reset in ~%u s", (unsigned)(PURRGO_IWDG_TIMEOUT_S));
  for (;;)
  {
  }
#elif (PURRGO_FI) == (PURRGO_FI_HARDFAULT)
  purrgo_log("FI: UsageFault (call to address 0), expect immediate reset");
  {
    void (*volatile bad)(void) = (void (*)(void))0U;   /* бит Thumb сброшен: INVSTATE */

    bad();
  }
  purrgo_log("FI: fault did not happen");
#elif (PURRGO_FI) == (PURRGO_FI_STOP_NO_ALARM)
  purrgo_log("FI: Stop 2 without alarm, expect IWDG reset in ~%u s", (unsigned)(PURRGO_IWDG_TIMEOUT_S));
  purrgo_timebase_wake_disarm();
  purrgo_swd_off();
  __disable_irq();
  for (uint32_t i = 0U; i < (sizeof(NVIC->ICER) / sizeof(NVIC->ICER[0])); i++)
  {
    NVIC->ICER[i] = 0xFFFFFFFFU;
    NVIC->ICPR[i] = 0xFFFFFFFFU;
  }
  for (;;)
  {
    HAL_PWREx_EnterSTOP2Mode(PWR_STOPENTRY_WFI);   /* IWDG не обслуживается */
  }
#else
#error "unknown PURRGO_FI"
#endif
}

#else

void purrgo_fi_service(uint32_t now_ms)
{
  (void)now_ms;
}

#endif
