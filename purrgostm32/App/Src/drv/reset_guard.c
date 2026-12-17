/*
 * Шаг 9.1.19: защита от цикла перезагрузок. См. reset_guard.h.
 */
#include "reset_guard.h"

#include "purrgo/boot_guard.h"

#include "buzzer.h"
#include "clock.h"
#include "eink.h"
#include "gnss_power.h"
#include "log.h"
#include "main.h"
#include "swd_gate.h"

#define BKP_GUARD    (TAMP->BKP0R)
#define BKP_FAULT    (TAMP->BKP1R)
#define FAULT_MARKER 0xFA17F00DUL

static purrgo_reset_kind_t s_kind;
static bool s_halt;
static bool s_healthy_done;
static uint32_t s_boot_ms;

static void bkp_access(void)
{
  __HAL_RCC_PWR_CLK_ENABLE();
  HAL_PWR_EnableBkUpAccess();
  SET_BIT(RCC->APB3ENR, RCC_APB3ENR_RTCAPBEN);
  (void)READ_BIT(RCC->APB3ENR, RCC_APB3ENR_RTCAPBEN);   /* задержка включения тактирования */
}

bool purrgo_reset_guard_early(uint32_t rcc_csr)
{
  bool halt = false;

  bkp_access();
  s_kind = PURRGO_RESET_NORMAL;
  if (BKP_FAULT == FAULT_MARKER)
  {
    s_kind = PURRGO_RESET_FAULT;
  }
  else if ((rcc_csr & RCC_CSR_IWDGRSTF) != 0U)
  {
    s_kind = PURRGO_RESET_WATCHDOG;
  }
  BKP_FAULT = 0U;
  SET_BIT(RCC->CSR, RCC_CSR_RMVF);   /* флаги сброса прочитаны: следующий сброс не должен их унаследовать */

  BKP_GUARD = purrgo_boot_guard_on_boot(BKP_GUARD, s_kind, &halt);
  s_halt = halt;
  return halt;
}

void purrgo_reset_guard_log(void)
{
  s_boot_ms = HAL_GetTick();
  s_healthy_done = false;
  /* Всегда: по этой строке на железе видно, что BKP0R пережил сброс (TODO.md, P0). */
  purrgo_log("BOOT: reset kind=%s, BKP0R=0x%08lX, restarts in a row: %u",
             (s_kind == PURRGO_RESET_FAULT) ? "FAULT" : ((s_kind == PURRGO_RESET_WATCHDOG) ? "WATCHDOG" : "NORMAL"),
             (unsigned long)BKP_GUARD, (unsigned)purrgo_boot_guard_count(BKP_GUARD));
  if (s_kind != PURRGO_RESET_NORMAL)
  {
    purrgo_log("BOOT: abnormal restart after %s, in a row: %u",
               (s_kind == PURRGO_RESET_FAULT) ? "HardFault/Error_Handler" : "WATCHDOG (MCU hang)",
               (unsigned)purrgo_boot_guard_count(BKP_GUARD));
  }
  if (s_halt)
  {
    purrgo_log("BOOT: too many abnormal restarts in a row, halting (switch the batteries off and on)");
  }
}

void purrgo_reset_guard_service(uint32_t now_ms)
{
  if (!s_healthy_done && ((uint32_t)(now_ms - s_boot_ms) >= (uint32_t)PURRGO_BOOT_GUARD_HEALTHY_MS))
  {
    s_healthy_done = true;
    BKP_GUARD = purrgo_boot_guard_on_healthy(BKP_GUARD);
    purrgo_log("BOOT: healthy for %lu s, restart counter reset", (unsigned long)(PURRGO_BOOT_GUARD_HEALTHY_MS / 1000UL));
  }
}

void purrgo_reset_guard_fault_reset(void)
{
  __disable_irq();
  bkp_access();
  BKP_FAULT = FAULT_MARKER;
  NVIC_SystemReset();
  for (;;)
  {
  }
}

void purrgo_reset_guard_halt(void)
{
  purrgo_buzzer_init();                 /* выводы излучателя в Low */
  purrgo_gnss_pwr_off();                /* EN = Low, PA2/PA3 в Hi-Z, VCC снят: модуль не подпитывается через линии UART */
  purrgo_eink_hat_off_after_reset();    /* аналог панели выключен принудительно, затем сон HAT */
  HAL_GPIO_WritePin(Alive_LED_GPIO_Port, Alive_LED_Pin, GPIO_PIN_SET);   /* светодиод погашен */
  purrgo_clock_slow();
  purrgo_swd_off();                     /* дальше только Stop 2 без пробуждения; вернуть SWD - NRST */

  __disable_irq();
  /* Будить нечему: все линии NVIC сняты, будильник LPTIM1 не взводится, IWDG ещё не запущен. */
  for (uint32_t i = 0U; i < (sizeof(NVIC->ICER) / sizeof(NVIC->ICER[0])); i++)
  {
    NVIC->ICER[i] = 0xFFFFFFFFU;
    NVIC->ICPR[i] = 0xFFFFFFFFU;
  }
  for (;;)
  {
    HAL_PWREx_EnterSTOP2Mode(PWR_STOPENTRY_WFI);
  }
}
