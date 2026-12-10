/*
 * Шаг 8.3: проверка переключения тактирования. См. clock.h.
 *
 * Фазы по PURRGO_STAGE8_CLOCK_HOLD_S секунд, начало каждой отмечено гудками (один тон на обеих частотах, если TIM16
 * настроен верно): 1 гудок - нагрузка на 4 МГц, 2 - нагрузка на 80 МГц, 3 - Sleep на 80 МГц. Затем измерение батарей на
 * 80 МГц и возврат на MSIS.
 */
#include "clock.h"

#if PURRGO_STAGE8_CLOCK_TEST

#include "battery.h"
#include "buzzer.h"
#include "gnss_cycle.h"
#include "log.h"
#include "main.h"
#include "timebase.h"
#include "watchdog.h"

#define PHASE_MS ((uint32_t)(PURRGO_STAGE8_CLOCK_HOLD_S) * 1000U)
/* Окно GNSS во время фаз обслуживается не реже, чем в главном цикле: иначе буфер приёма переполнился бы. */
#define POLL_MS  250U

static volatile uint32_t s_sink;

static void log_battery(const char *tag)
{
  purrgo_battery_t batt;

  if (purrgo_battery_measure(&batt))
  {
    purrgo_log("CLOCK %s: BATT vdda=%u mV vref_raw=%u pin_raw=%u pack=%u mV", tag, (unsigned)batt.vdda_mv,
               (unsigned)batt.vrefint_raw, (unsigned)batt.pin_raw, (unsigned)batt.pack_mv);
  }
  else
  {
    purrgo_log("CLOCK %s: battery measurement FAILED", tag);
  }
}

static void beeps(uint32_t count)
{
  for (uint32_t i = 0U; i < count; i++)
  {
    (void)purrgo_buzzer_beep(2700U, 50U, 60U, false);
    HAL_Delay(120);
  }
}

static void log_clocks(const char *tag)
{
  purrgo_log("CLOCK %s: SYSCLK=%lu CR=%08lX CFGR1=%08lX PLL1CFGR=%08lX", tag, (unsigned long)HAL_RCC_GetSysClockFreq(),
             (unsigned long)RCC->CR, (unsigned long)RCC->CFGR1, (unsigned long)RCC->PLL1CFGR);
  purrgo_log("CLOCK %s: VOSR=%08lX ACR=%08lX CCIPR3=%08lX", tag, (unsigned long)PWR->VOSR, (unsigned long)FLASH->ACR,
             (unsigned long)RCC->CCIPR3);
}

/* Счётная нагрузка на ms миллисекунд; возвращает число выполненных порций (мера скорости). */
static uint32_t busy(uint32_t ms)
{
  const uint32_t t0 = HAL_GetTick();
  uint32_t polled = t0;
  uint32_t chunks = 0U;
  uint32_t x = 2463534242UL;

  while ((HAL_GetTick() - t0) < ms)
  {
    for (uint32_t i = 0U; i < 200U; i++)
    {
      x ^= x << 13;
      x ^= x >> 17;
      x ^= x << 5;
    }
    s_sink = x;
    chunks++;
    purrgo_iwdg_refresh();
    if ((HAL_GetTick() - polled) >= POLL_MS)
    {
      polled = HAL_GetTick();
      purrgo_gnss_cycle_poll();
    }
  }
  return chunks;
}

/* Sleep (не Stop) на ms миллисекунд; будят будильник LPTIM1 и кнопки. */
static void sleep_for(uint32_t ms)
{
  const uint32_t t0 = HAL_GetTick();
  uint32_t passed = 0U;

  while (passed < ms)
  {
    purrgo_iwdg_refresh();
    purrgo_gnss_cycle_poll();
    __disable_irq();
    if (purrgo_timebase_wake_arm(((ms - passed) > POLL_MS) ? POLL_MS : (ms - passed)))
    {
      __WFI();
    }
    purrgo_timebase_wake_disarm();
    __enable_irq();
    passed = HAL_GetTick() - t0;
  }
}

void purrgo_clock_test_run(void)
{
  purrgo_clock_slow();
  log_clocks("before");
  beeps(1U);
  const uint32_t slow_chunks = busy(PHASE_MS);

  uint32_t t0 = HAL_GetTick();

  if (!purrgo_clock_fast())
  {
    return;
  }
  const uint32_t up_ms = HAL_GetTick() - t0;

  log_clocks("fast");
  beeps(2U);
  const uint32_t fast_chunks = busy(PHASE_MS);

  beeps(3U);
  sleep_for(PHASE_MS);

  log_battery("fast");

  t0 = HAL_GetTick();
  purrgo_clock_slow();
  const uint32_t down_ms = HAL_GetTick() - t0;

  log_clocks("after");
  log_battery("after");   /* сразу после fast: отличить просадку батарей от влияния частоты на АЦП */
  purrgo_log("CLOCK: busy chunks 4 MHz=%lu 80 MHz=%lu (x%lu.%lu), switch up %lu ms, down %lu ms",
             (unsigned long)slow_chunks, (unsigned long)fast_chunks,
             (unsigned long)((slow_chunks != 0U) ? (fast_chunks / slow_chunks) : 0U),
             (unsigned long)((slow_chunks != 0U) ? (((fast_chunks * 10U) / slow_chunks) % 10U) : 0U),
             (unsigned long)up_ms, (unsigned long)down_ms);
}

#endif /* PURRGO_STAGE8_CLOCK_TEST */
