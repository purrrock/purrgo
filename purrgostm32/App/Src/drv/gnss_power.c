/*
 * Питание GNSS через ключ MT9700-N и EN модуля. См. gnss_power.h.
 */
#include "gnss_power.h"

#include "main.h"

/* GNSS включён (PB5 и PB0 в High). */
static bool s_on;
/* Было ли хотя бы одно выключение: до него момент снятия VCC неизвестен (сброс МК мог произойти при включённом GNSS). */
static bool s_off_known;
/* HAL_GetTick() в момент снятия VCC (PB5 Low) или первого выключения после старта. */
static uint32_t s_off_at_ms;

/* PA2 (LPUART1_TX) и PA3 (LPUART1_RX) в Analog без подтяжки: Hi-Z при выключенном модуле. */
static void uart_lines_hiz(void)
{
  GPIO_InitTypeDef g = {0};

  g.Pin = GPIO_PIN_2 | GPIO_PIN_3;
  g.Mode = GPIO_MODE_ANALOG;
  g.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(GPIOA, &g);
}

void purrgo_gnss_power_off(void)
{
  const bool was_on = s_on;

  if (PURRGO_GNSS_PWR_OFF_ABRUPT && was_on)
  {
    /* Тест BBR: VCC снимается при EN = High, EN следом (см. gnss_power.h). */
    HAL_GPIO_WritePin(GNSS_PWR_GPIO_Port, GNSS_PWR_Pin, GPIO_PIN_RESET);
    HAL_GPIO_WritePin(GNSS_EN_GPIO_Port, GNSS_EN_Pin, GPIO_PIN_RESET);
    uart_lines_hiz();
  }
  else
  {
    /* 1. EN модуля в Low (при выключенном ключе он уже Low: запись ничего не меняет). */
    HAL_GPIO_WritePin(GNSS_EN_GPIO_Port, GNSS_EN_Pin, GPIO_PIN_RESET);
    /* 2. Линии UART в Hi-Z до снятия VCC: ни High, ни Low в обесточенный модуль. */
    uart_lines_hiz();
    /* 3. Модулю время закончить работу, затем снять VCC. */
    if (was_on)
    {
      HAL_Delay(PURRGO_GNSS_PWR_OFF_DELAY_MS);
    }
    HAL_GPIO_WritePin(GNSS_PWR_GPIO_Port, GNSS_PWR_Pin, GPIO_PIN_RESET);
  }

  /* Момент снятия VCC. При первом вызове после старта VCC мог быть снят только что (MX_GPIO_Init), считаем от сейчас. */
  if (was_on || !s_off_known)
  {
    s_off_at_ms = HAL_GetTick();
    s_off_known = true;
  }
  s_on = false;
}

void purrgo_gnss_power_on(void)
{
  if (s_on)
  {
    return;
  }

  if (!s_off_known)
  {
    purrgo_gnss_power_off();   /* состояние после сброса неизвестно: сначала безопасное выключенное */
  }

  /*
   * Разность по модулю 2^32. HAL_GetTick() набирает старшие разряды только при чтении (timebase.h): если между
   * вызовами прошло больше 65 с, значение может оказаться меньше настоящего, и тогда мы лишь подождём лишнее
   * (не больше PURRGO_GNSS_PWR_MIN_OFF_MS). Недождаться нельзя: меньше 65 с счётчик считает верно.
   */
  const uint32_t off_ms = HAL_GetTick() - s_off_at_ms;
  if (off_ms < PURRGO_GNSS_PWR_MIN_OFF_MS)
  {
    HAL_Delay(PURRGO_GNSS_PWR_MIN_OFF_MS - off_ms);
  }

  HAL_GPIO_WritePin(GNSS_PWR_GPIO_Port, GNSS_PWR_Pin, GPIO_PIN_SET);
  HAL_Delay(PURRGO_GNSS_PWR_ON_EN_DELAY_MS);
  HAL_GPIO_WritePin(GNSS_EN_GPIO_Port, GNSS_EN_Pin, GPIO_PIN_SET);
  s_on = true;
}

bool purrgo_gnss_power_is_on(void)
{
  return s_on;
}
