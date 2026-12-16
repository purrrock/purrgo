/*
 * Шаг 9.1.16: питание. См. power_port.h. Перенесено из old-stm32-final:stm32/port/power/ (battery_adc.c, power_source.c,
 * supply_pvd.c, power_stm32.c, purrgo_stop2_power_off() из stop_mode.c).
 */
#include "power_port.h"

#include "purrgo/battery.h"
#include "purrgo/hardware_config.h"
#include "purrgo/hw_fault.h"
#include "purrgo/logger.h"
#include "purrgo/power.h"
#include "purrgo/supply.h"

#include "batt_adc.h"
#include "buzzer.h"
#include "clock.h"
#include "fs_port.h"
#include "gnss_power.h"
#include "log.h"
#include "main.h"
#include "swd_gate.h"
#include "timebase.h"
#include "watchdog.h"

#include <stdbool.h>

/* Ожидание отпускания K1 перед сном, мс: вход в сон с нажатой кнопкой не будит. */
#define K1_RELEASE_TIMEOUT_MS 3000U
#define K1_DEBOUNCE_MS        30U

/* Будильник в POWER OFF, мс: не больше половины таймаута IWDG (он считает и в Stop 2). */
#if PURRGO_IWDG_ENABLED && ((PURRGO_IWDG_TIMEOUT_S) * 500U < 30000U)
#define OFF_WAKE_MS ((PURRGO_IWDG_TIMEOUT_S) * 500U)
#else
#define OFF_WAKE_MS 30000U
#endif

/* ---------------------------------- батарея ---------------------------------- */

uint16_t purrgo_platform_battery_pin_mv(void)
{
  static bool s_measured;
  static uint16_t s_pin_mv;
  static uint32_t s_measured_ms;

  const uint32_t now = HAL_GetTick();

  if (s_measured && ((uint32_t)(now - s_measured_ms) < PURRGO_HW_BATT_PERIOD_MS))
  {
    return s_pin_mv;
  }

  purrgo_batt_sample_t sample;

  s_measured = true;
  s_measured_ms = now;
  if (purrgo_batt_adc_measure(&sample))
  {
    s_pin_mv = sample.pin_mv;
    purrgo_hw_fault_clear(PURRGO_HWF_BATTERY);
  }
  else
  {
    /* Сбой: остаётся прошлое значение (0, если его не было), повтор через период. */
    purrgo_hw_fault(PURRGO_HWF_BATTERY, "ADC measurement failed");
  }
  return s_pin_mv;
}

bool purrgo_platform_ext_power_present(void)
{
#if (PURRGO_HW_ORING_PRESENT != 0)
  /* LM66200 ST: низкий уровень - открыт вход 5 В. */
  return HAL_GPIO_ReadPin(PWR_SRC_GPIO_Port, PWR_SRC_Pin) == GPIO_PIN_RESET;
#else
  return false;
#endif
}

/* ------------------------------------ PVD ------------------------------------ */

static bool s_pvd_ready;

void purrgo_power_port_init(void)
{
#if PURRGO_SUPPLY_PVD
  __HAL_RCC_PWR_CLK_ENABLE();

  PWR_PVDTypeDef cfg = {
      .PVDLevel = PURRGO_SUPPLY_PVD_LEVEL,
      .Mode = PWR_PVD_MODE_NORMAL, /* без прерывания и события: флаг опрашивается */
  };

  if (HAL_PWR_ConfigPVD(&cfg) != HAL_OK)
  {
    purrgo_hw_fault(PURRGO_HWF_SYSTEM, "PVD config failed");
    return;
  }
  HAL_PWR_EnablePVD();
  HAL_Delay(1U); /* запуск компаратора - микросекунды */
  s_pvd_ready = true;
  purrgo_log("Supply: PVD on, VDD %s threshold", purrgo_platform_supply_low() ? "below" : "above");
#else
  purrgo_log("Supply: PVD disabled by build flag");
#endif
}

bool purrgo_platform_supply_low(void)
{
  return s_pvd_ready && ((PWR->SVMSR & PWR_SVMSR_PVDO) != 0U);
}

uint32_t purrgo_power_port_next_ms(void)
{
  if (purrgo_platform_supply_low() && !purrgo_supply_storage_blocked())
  {
    return PURRGO_SUPPLY_LOW_CONFIRM_MS;
  }
  return UINT32_MAX;
}

/* --------------------------------- POWER OFF --------------------------------- */

void purrgo_platform_storage_unmount(void)
{
  purrgo_iwdg_refresh(); /* дальше до сна идут блокирующие SD и e-ink */
  purrgo_fs_unmount();
  purrgo_log("Power: SD unmounted and off");
}

void purrgo_platform_enter_power_off(void)
{
  purrgo_log("Power: off, wake by K1 only (then reset)");

  purrgo_gnss_pwr_off();
  purrgo_buzzer_init(); /* выводы излучателя в Low */
  HAL_GPIO_WritePin(Alive_LED_GPIO_Port, Alive_LED_Pin, GPIO_PIN_SET);
  if (s_pvd_ready)
  {
    s_pvd_ready = false;
    HAL_PWR_DisablePVD();
  }
  purrgo_clock_slow();

  const uint32_t t0 = HAL_GetTick();

  while ((HAL_GPIO_ReadPin(K1_GPIO_Port, K1_Pin) == GPIO_PIN_RESET) &&
         ((uint32_t)(HAL_GetTick() - t0) < K1_RELEASE_TIMEOUT_MS))
  {
    purrgo_iwdg_refresh();
  }
  HAL_Delay(K1_DEBOUNCE_MS);

  purrgo_swd_off();      /* дальше только Stop 2; вернуть SWD - NRST */
  purrgo_swd_service();

  __disable_irq();
  /* Будить должна только K1 (и будильник LPTIM1 ради IWDG): все остальные линии NVIC снимаются. */
  for (uint32_t i = 0U; i < (sizeof(NVIC->ICER) / sizeof(NVIC->ICER[0])); i++)
  {
    NVIC->ICER[i] = 0xFFFFFFFFU;
    NVIC->ICPR[i] = 0xFFFFFFFFU;
  }
  __HAL_GPIO_EXTI_CLEAR_RISING_IT(K1_Pin);
  __HAL_GPIO_EXTI_CLEAR_FALLING_IT(K1_Pin);
  NVIC_EnableIRQ(EXTI0_IRQn); /* K1 = PA0 */
  NVIC_EnableIRQ(LPTIM1_IRQn);

  /* Прерывания замаскированы (PRIMASK): они только будят из WFI, обработчики не выполняются. */
  for (;;)
  {
    purrgo_iwdg_refresh();
    /*
     * Сначала сброс ожидающего и фронта отпускания, потом проверка спада: нажатие после проверки снова выставит
     * ожидающее, и WFI не уснёт.
     */
    __HAL_GPIO_EXTI_CLEAR_RISING_IT(K1_Pin);
    NVIC_ClearPendingIRQ(EXTI0_IRQn);
    /* Нажатие K1 (спад) - перезапуск, как при включении питания. */
    if (__HAL_GPIO_EXTI_GET_FALLING_IT(K1_Pin) != 0U)
    {
      NVIC_SystemReset();
    }
    if (purrgo_timebase_wake_arm(OFF_WAKE_MS))
    {
      HAL_PWREx_EnterSTOP2Mode(PWR_STOPENTRY_WFI);
      purrgo_timebase_wake_disarm();
    }
    /* Будильник оставляет ожидающее прерывание в NVIC: без сброса следующий WFI не уснёт. */
    NVIC_ClearPendingIRQ(LPTIM1_IRQn);
  }
}
