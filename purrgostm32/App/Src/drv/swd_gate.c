/*
 * Отключение SWD перед Stop 2, см. swd_gate.h.
 */
#include "swd_gate.h"

#include <stdbool.h>

#include "log.h"
#include "main.h"

#if PURRGO_SWD_OFF_IN_STOP

static bool s_off;
static bool s_log_pending;

void purrgo_swd_off(void)
{
  if (s_off)
  {
    return;
  }
  s_off = true;

  GPIO_InitTypeDef gpio = {0};

  gpio.Pin = GPIO_PIN_13 | GPIO_PIN_14;   /* PA13 SWDIO, PA14 SWCLK */
  gpio.Mode = GPIO_MODE_ANALOG;
  gpio.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(GPIOA, &gpio);

  /* Отладчик мог выставить удержание тактирования и заморозку периферии: они живут до сброса по питанию. */
  CLEAR_BIT(DBGMCU->CR, DBGMCU_CR_DBG_STOP | DBGMCU_CR_DBG_STANDBY);
  DBGMCU->APB1FZR1 = 0U;
  DBGMCU->APB1FZR2 = 0U;
  DBGMCU->APB2FZR = 0U;
  DBGMCU->APB3FZR = 0U;
  DBGMCU->AHB1FZR = 0U;
  DBGMCU->AHB3FZR = 0U;

  s_log_pending = true;
}

void purrgo_swd_service(void)
{
  if (s_log_pending)
  {
    s_log_pending = false;
    purrgo_log("SWD: off (PA13/PA14 analog, DBGMCU cleared), press NRST to reconnect the debugger");
  }
}

#else

void purrgo_swd_off(void)
{
}

void purrgo_swd_service(void)
{
}

#endif
