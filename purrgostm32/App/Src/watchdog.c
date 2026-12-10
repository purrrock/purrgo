/*
 * IWDG, см. watchdog.h.
 */
#include "watchdog.h"

#include <stdbool.h>

#include "iwdg.h"
#include "log.h"
#include "main.h"

static uint32_t s_boot_csr;

void purrgo_iwdg_note_reset(uint32_t rcc_csr)
{
  s_boot_csr = rcc_csr;
  if ((rcc_csr & RCC_CSR_IWDGRSTF) != 0U)
  {
    purrgo_log("IWDG: previous reset was by the watchdog");
  }
}

#if PURRGO_STAGE8_IWDG_S != 0

#define IWDG_LSI_HZ   32000U
#define IWDG_PRESC    256U
/* Таймаут = (reload + 1) * 256 / 32000 с: 125 отсчётов на секунду, 32 с - предел (reload 3999 из 4095). */
#define IWDG_RELOAD   ((((uint32_t)PURRGO_STAGE8_IWDG_S * IWDG_LSI_HZ) / IWDG_PRESC) - 1U)

static bool s_started;

static bool stop_option_runs(void)
{
  return (FLASH->OPTR & FLASH_OPTR_IWDG_STOP) != 0U;
}

/*
 * Привести option byte IWDG_STOP к заказанному значению. Запись - HAL_FLASHEx_OBProgram, затем OBL launch (сброс МК, назад
 * не возвращается). Если сброс был от загрузчика option byte, а значение всё ещё отличается, повторять нельзя (иначе цикл
 * перезапусков): строка в лог и работаем с тем, что есть.
 */
static void match_stop_option(void)
{
  const bool want_run = (PURRGO_STAGE8_IWDG_STOP_RUN != 0);

  if (stop_option_runs() == want_run)
  {
    return;
  }
  if ((s_boot_csr & RCC_CSR_OBLRSTF) != 0U)
  {
    purrgo_log("IWDG: option byte IWDG_STOP did not change after the reload, leaving it (now %s in Stop)",
               stop_option_runs() ? "running" : "frozen");
    return;
  }

  FLASH_OBProgramInitTypeDef ob = {0};

  ob.OptionType = OPTIONBYTE_USER;
  ob.USERType = OB_USER_IWDG_STOP;
  ob.USERConfig = want_run ? OB_IWDG_STOP_RUN : OB_IWDG_STOP_FREEZE;
  purrgo_log("IWDG: option byte IWDG_STOP %s -> %s, programming and restarting", stop_option_runs() ? "run" : "freeze",
             want_run ? "run" : "freeze");
  if ((HAL_FLASH_Unlock() == HAL_OK) && (HAL_FLASH_OB_Unlock() == HAL_OK) && (HAL_FLASHEx_OBProgram(&ob) == HAL_OK))
  {
    (void)HAL_FLASH_OB_Launch();   /* сброс МК */
  }
  purrgo_log("IWDG: option byte programming failed");
  (void)HAL_FLASH_OB_Lock();
  (void)HAL_FLASH_Lock();
}

void purrgo_iwdg_start(void)
{
  match_stop_option();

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
  purrgo_log("IWDG: started, timeout %u s (reload %lu, prescaler 256), counter %s in Stop, wake cap %lu ms",
             (unsigned)PURRGO_STAGE8_IWDG_S, (unsigned long)IWDG_RELOAD, stop_option_runs() ? "runs" : "frozen",
             (unsigned long)(PURRGO_IWDG_COUNTS_IN_STOP ? ((uint32_t)PURRGO_STAGE8_IWDG_S * 500U) : 0U));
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
