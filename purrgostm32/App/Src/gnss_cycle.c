/*
 * Шаг 4.3: циклическое включение GNSS ключом. См. gnss_cycle.h.
 */
#include "gnss_cycle.h"

#if PURRGO_STAGE4_GNSS_ON_S != 0

#include "gnss_power.h"
#include "log.h"
#include "main.h"

/* Цикл идёт (false до init и после единственного окна). */
static bool s_active;
/* Срок следующего события, HAL_GetTick(). */
static uint32_t s_next_ms;
/* Номер окна. */
static uint32_t s_window;

static void log_pins(const char *what)
{
  purrgo_log("GNSS #%lu: %s (GNSS_PWR=%d GNSS_EN=%d)", (unsigned long)s_window, what,
             (int)HAL_GPIO_ReadPin(GNSS_PWR_GPIO_Port, GNSS_PWR_Pin),
             (int)HAL_GPIO_ReadPin(GNSS_EN_GPIO_Port, GNSS_EN_Pin));
}

void purrgo_gnss_cycle_init(void)
{
  s_active = true;
  s_next_ms = HAL_GetTick();
}

void purrgo_gnss_cycle_poll(void)
{
  if (!s_active || ((int32_t)(HAL_GetTick() - s_next_ms) < 0))
  {
    return;
  }

  if (!purrgo_gnss_power_is_on())
  {
    s_window++;
    purrgo_gnss_power_on();
    log_pins("on");
    s_next_ms = HAL_GetTick() + (uint32_t)PURRGO_STAGE4_GNSS_ON_S * 1000U;
  }
  else
  {
    purrgo_gnss_power_off();
    log_pins("off");
#if PURRGO_STAGE4_GNSS_OFF_S != 0
    s_next_ms = HAL_GetTick() + (uint32_t)PURRGO_STAGE4_GNSS_OFF_S * 1000U;
#else
    s_active = false;   /* одно окно */
#endif
  }
}

uint32_t purrgo_gnss_cycle_next_ms(void)
{
  if (!s_active)
  {
    return PURRGO_GNSS_CYCLE_NO_EVENT;
  }
  const int32_t rem = (int32_t)(s_next_ms - HAL_GetTick());
  return (rem < 1) ? 1U : (uint32_t)rem;
}

#endif /* PURRGO_STAGE4_GNSS_ON_S != 0 */
