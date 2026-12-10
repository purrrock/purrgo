/*
 * Переключение тактирования MSIS 4 МГц <-> PLL 80 МГц. См. clock.h.
 */
#include "clock.h"

#include "hat_power.h"
#include "log.h"
#include "main.h"
#include "sd_drv.h"

#if (PURRGO_STAGE8_CLOCK_HOLD_S) < 1 || (PURRGO_STAGE8_CLOCK_HOLD_S) > 10
#error "PURRGO_STAGE8_CLOCK_HOLD_S must be 1..10"
#endif

/* Все шины без деления, SYSCLK из source. */
static bool set_sysclk(uint32_t source, uint32_t latency)
{
  RCC_ClkInitTypeDef clk = {0};

  clk.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2 |
                  RCC_CLOCKTYPE_PCLK3;
  clk.SYSCLKSource = source;
  clk.AHBCLKDivider = RCC_SYSCLK_DIV1;
  clk.APB1CLKDivider = RCC_HCLK_DIV1;
  clk.APB2CLKDivider = RCC_HCLK_DIV1;
  clk.APB3CLKDivider = RCC_HCLK_DIV1;
  return HAL_RCC_ClockConfig(&clk, latency) == HAL_OK;
}

/* Частота шин сменилась: включённые SPI получают новый делитель. */
static void notify_drivers(void)
{
  purrgo_hat_clock_changed();
  purrgo_sd_clock_changed();
}

static bool is_slow(void)
{
  return (__HAL_RCC_GET_SYSCLK_SOURCE() == RCC_SYSCLKSOURCE_STATUS_MSI) &&
         ((RCC->CR & (RCC_CR_PLL1ON | RCC_CR_HSION)) == 0U) &&
         (HAL_PWREx_GetVoltageRange() == PWR_REGULATOR_VOLTAGE_SCALE4);
}

bool purrgo_clock_is_fast(void)
{
  return __HAL_RCC_GET_SYSCLK_SOURCE() == RCC_SYSCLKSOURCE_STATUS_PLLCLK;
}

bool purrgo_clock_fast(void)
{
  if (__HAL_RCC_GET_SYSCLK_SOURCE() == RCC_SYSCLKSOURCE_STATUS_PLLCLK)
  {
    return true;
  }

  /* Порядок как в генерируемом SystemClock_Config() старого проекта: напряжение, PLL, переключение SYSCLK. */
  bool ok = HAL_PWREx_ControlVoltageScaling(PWR_REGULATOR_VOLTAGE_SCALE2) == HAL_OK;

  if (ok)
  {
    RCC_OscInitTypeDef osc = {0};

    osc.OscillatorType = RCC_OSCILLATORTYPE_HSI;
    osc.HSIState = RCC_HSI_ON;
    osc.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
    osc.PLL.PLLState = RCC_PLL_ON;
    osc.PLL.PLLSource = RCC_PLLSOURCE_HSI;
    osc.PLL.PLLMBOOST = RCC_PLLMBOOST_DIV1;
    osc.PLL.PLLM = 1;
    osc.PLL.PLLN = 10;
    osc.PLL.PLLP = 2;
    osc.PLL.PLLQ = 2;
    osc.PLL.PLLR = 2;
    osc.PLL.PLLRGE = RCC_PLLVCIRANGE_1;
    osc.PLL.PLLFRACN = 0;
    ok = HAL_RCC_OscConfig(&osc) == HAL_OK;
  }
  if (ok)
  {
    ok = set_sysclk(RCC_SYSCLKSOURCE_PLLCLK, FLASH_LATENCY_2);
  }
  if (!ok)
  {
    purrgo_clock_slow();
    purrgo_log("CLOCK: switch to 80 MHz FAILED");
    return false;
  }
  notify_drivers();
  return true;
}

void purrgo_clock_slow(void)
{
  if (is_slow())
  {
    return;
  }

  bool ok = true;

  /* MSIS в режиме fast не выключается, поэтому переключиться на него можно сразу. */
  if (__HAL_RCC_GET_SYSCLK_SOURCE() != RCC_SYSCLKSOURCE_STATUS_MSI)
  {
    ok = set_sysclk(RCC_SYSCLKSOURCE_MSI, FLASH_LATENCY_0);
  }
  if (ok)
  {
    RCC_OscInitTypeDef osc = {0};

    osc.OscillatorType = RCC_OSCILLATORTYPE_NONE;
    osc.PLL.PLLState = RCC_PLL_OFF;
    ok = HAL_RCC_OscConfig(&osc) == HAL_OK;
  }
  if (ok)
  {
    /* Не через HAL_RCC_OscConfig(): при идущем приёме GNSS LPUART1 держит HSI16 запрошенным, HSIRDY не снимется и HAL
     * вернул бы таймаут. Бит HSION снимаем сами и флаг готовности не ждём. */
    __HAL_RCC_HSI_DISABLE();
    ok = HAL_PWREx_ControlVoltageScaling(PWR_REGULATOR_VOLTAGE_SCALE4) == HAL_OK;
  }
  notify_drivers();
  if (!ok)
  {
    purrgo_log("CLOCK: return to MSIS FAILED, CR=%08lX CFGR1=%08lX", (unsigned long)RCC->CR, (unsigned long)RCC->CFGR1);
  }
}

uint32_t purrgo_clock_spi_prescaler(uint32_t pclk_hz, uint32_t max_hz)
{
  uint32_t n = 0U;   /* делитель 2 << n, поле MBR */

  while ((n < 7U) && ((pclk_hz >> (n + 1U)) > max_hz))
  {
    n++;
  }
  return n << SPI_CFG1_MBR_Pos;
}
