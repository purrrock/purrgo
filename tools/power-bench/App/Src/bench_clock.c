#include "bench.h"

typedef enum { SRC_HSI, SRC_MSI, SRC_PLL } src_t;

typedef struct {
  const char *name;
  src_t src;
  uint32_t msi_range;
  uint32_t pll_n;
  uint32_t pll_r;
  uint32_t vrange;
  uint32_t latency;
} clk_t;

/* Число wait states выбрано с запасом (см. RM0456, таблица wait states). */
static const clk_t k_clk[BENCH_CLK_COUNT] = {
  [BENCH_CLK_160]   = {"160 MHz PLL, Range 1", SRC_PLL, 0, 10, 1, PWR_REGULATOR_VOLTAGE_SCALE1, FLASH_LATENCY_4},
  [BENCH_CLK_80]    = {"80 MHz PLL, Range 2",  SRC_PLL, 0, 10, 2, PWR_REGULATOR_VOLTAGE_SCALE2, FLASH_LATENCY_3},
  [BENCH_CLK_16_R2] = {"16 MHz HSI, Range 2",  SRC_HSI, 0, 0, 0,  PWR_REGULATOR_VOLTAGE_SCALE2, FLASH_LATENCY_1},
  [BENCH_CLK_16_R4] = {"16 MHz HSI, Range 4",  SRC_HSI, 0, 0, 0,  PWR_REGULATOR_VOLTAGE_SCALE4, FLASH_LATENCY_2},
  [BENCH_CLK_4M]    = {"4 MHz MSI, Range 4",   SRC_MSI, RCC_MSIRANGE_4, 0, 0, PWR_REGULATOR_VOLTAGE_SCALE4, FLASH_LATENCY_0},
  [BENCH_CLK_80_R1] = {"80 MHz PLL, Range 1",  SRC_PLL, 0, 10, 2, PWR_REGULATOR_VOLTAGE_SCALE1, FLASH_LATENCY_2},
  [BENCH_CLK_1M]    = {"1 MHz MSI, Range 4",   SRC_MSI, RCC_MSIRANGE_7, 0, 0, PWR_REGULATOR_VOLTAGE_SCALE4, FLASH_LATENCY_0},
};

const char *bench_clk_name(bench_clk_id_t id)
{
  return (id < BENCH_CLK_COUNT) ? k_clk[id].name : "?";
}

static void bus_dividers(RCC_ClkInitTypeDef *c)
{
  c->ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_PCLK1 |
                 RCC_CLOCKTYPE_PCLK2 | RCC_CLOCKTYPE_PCLK3;
  c->AHBCLKDivider = RCC_SYSCLK_DIV1;
  c->APB1CLKDivider = RCC_HCLK_DIV1;
  c->APB2CLKDivider = RCC_HCLK_DIV1;
  c->APB3CLKDivider = RCC_HCLK_DIV1;
}

/*
 * Безопасная последовательность из любого исходного состояния:
 *  1) HSI16 -> SYSCLK, максимум wait states (16 МГц допустимо в любом Range)
 *  2) выключаем PLL, переключаем Range
 *  3) настраиваем целевой источник, переключаем SYSCLK и выставляем целевые wait states
 *  4) гасим все неиспользуемые генераторы (иначе они попадут в замер)
 * HAL_RCC_* используют HAL_GetTick(), поэтому SysTick должен быть запущен.
 */
HAL_StatusTypeDef bench_clk_apply(bench_clk_id_t id)
{
  if (id >= BENCH_CLK_COUNT) return HAL_ERROR;
  const clk_t *p = &k_clk[id];
  RCC_OscInitTypeDef o = {0};
  RCC_ClkInitTypeDef c = {0};

  /* 1 */
  o.OscillatorType = RCC_OSCILLATORTYPE_HSI;
  o.HSIState = RCC_HSI_ON;
  o.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
  o.PLL.PLLState = RCC_PLL_NONE;
  if (HAL_RCC_OscConfig(&o) != HAL_OK) return HAL_ERROR;
  bus_dividers(&c);
  c.SYSCLKSource = RCC_SYSCLKSOURCE_HSI;
  if (HAL_RCC_ClockConfig(&c, FLASH_LATENCY_4) != HAL_OK) return HAL_ERROR;

  /* 2 */
  RCC_OscInitTypeDef pll_off = {0};
  pll_off.OscillatorType = RCC_OSCILLATORTYPE_NONE;
  pll_off.PLL.PLLState = RCC_PLL_OFF;
  if (HAL_RCC_OscConfig(&pll_off) != HAL_OK) return HAL_ERROR;
  if (HAL_PWREx_ControlVoltageScaling(p->vrange) != HAL_OK) return HAL_ERROR;

  /* 3 */
  RCC_OscInitTypeDef t = {0};
  switch (p->src) {
  case SRC_PLL:
    t.OscillatorType = RCC_OSCILLATORTYPE_HSI;
    t.HSIState = RCC_HSI_ON;
    t.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
    t.PLL.PLLState = RCC_PLL_ON;
    t.PLL.PLLSource = RCC_PLLSOURCE_HSI;
    t.PLL.PLLMBOOST = RCC_PLLMBOOST_DIV1;
    t.PLL.PLLM = 1;
    t.PLL.PLLN = p->pll_n;
    t.PLL.PLLP = 2;
    t.PLL.PLLQ = 2;
    t.PLL.PLLR = p->pll_r;
    t.PLL.PLLRGE = RCC_PLLVCIRANGE_1;
    t.PLL.PLLFRACN = 0;
    c.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    break;
  case SRC_MSI:
    t.OscillatorType = RCC_OSCILLATORTYPE_MSI;
    t.MSIState = RCC_MSI_ON;
    t.MSICalibrationValue = RCC_MSICALIBRATION_DEFAULT;
    t.MSIClockRange = p->msi_range;
    t.PLL.PLLState = RCC_PLL_NONE;
    c.SYSCLKSource = RCC_SYSCLKSOURCE_MSI;
    break;
  default:
    t.OscillatorType = RCC_OSCILLATORTYPE_NONE;
    t.PLL.PLLState = RCC_PLL_NONE;
    c.SYSCLKSource = RCC_SYSCLKSOURCE_HSI;
    break;
  }
  if (HAL_RCC_OscConfig(&t) != HAL_OK) return HAL_ERROR;
  if (HAL_RCC_ClockConfig(&c, p->latency) != HAL_OK) return HAL_ERROR;

  /* 4 */
  RCC_OscInitTypeDef off = {0};
  off.PLL.PLLState = RCC_PLL_NONE;
  off.OscillatorType = RCC_OSCILLATORTYPE_MSIK;
  off.MSIKState = RCC_MSIK_OFF;
  off.MSIKClockRange = RCC_MSIKRANGE_4;
  if (HAL_RCC_OscConfig(&off) != HAL_OK) return HAL_ERROR;
  if (p->src != SRC_MSI) {
    RCC_OscInitTypeDef m = {0};
    m.OscillatorType = RCC_OSCILLATORTYPE_MSI;
    m.MSIState = RCC_MSI_OFF;
    m.MSIClockRange = RCC_MSIRANGE_4;
    m.PLL.PLLState = RCC_PLL_NONE;
    if (HAL_RCC_OscConfig(&m) != HAL_OK) return HAL_ERROR;
  }
  if (p->src == SRC_MSI) {
    RCC_OscInitTypeDef h = {0};
    h.OscillatorType = RCC_OSCILLATORTYPE_HSI;
    h.HSIState = RCC_HSI_OFF;
    h.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
    h.PLL.PLLState = RCC_PLL_NONE;
    if (HAL_RCC_OscConfig(&h) != HAL_OK) return HAL_ERROR;
  }
  /* LSI не нужен, если RTC тактируется от LSE */
  if (((RCC->BDCR & RCC_BDCR_RTCSEL) == RCC_BDCR_RTCSEL_0) && ((RCC->BDCR & RCC_BDCR_LSION) != 0U)) {
    RCC_OscInitTypeDef l = {0};
    l.OscillatorType = RCC_OSCILLATORTYPE_LSI;
    l.LSIState = RCC_LSI_OFF;
    l.PLL.PLLState = RCC_PLL_NONE;
    if (HAL_RCC_OscConfig(&l) != HAL_OK) return HAL_ERROR;
  }
  return HAL_OK;
}
