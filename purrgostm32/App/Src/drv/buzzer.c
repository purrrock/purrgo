/*
 * Пьезоизлучатель на TIM16, см. buzzer.h.
 */
#include "buzzer.h"

#include "log.h"
#include "main.h"
#include "tim.h"

#define BUZZER_FREQ_MIN_HZ 200U
#define BUZZER_FREQ_MAX_HZ 20000U
#define BUZZER_MS_MAX      10000U

static bool s_tone_active;
static bool s_tone_bridge;

/* Частота тактирования TIM16 (APB2): при предделителе APB2 не 1 таймеры работают на удвоенной. */
static uint32_t timer_clock_hz(void)
{
  const uint32_t ppre2 = (RCC->CFGR2 & RCC_CFGR2_PPRE2) >> RCC_CFGR2_PPRE2_Pos;   /* 0..3 - без деления */
  const uint32_t pclk2 = HAL_RCC_GetPCLK2Freq();

  return (ppre2 < 4U) ? pclk2 : (pclk2 * 2U);
}

/* Вывод - обычный выход в Low. */
static void pin_low(GPIO_TypeDef *port, uint16_t pin)
{
  GPIO_InitTypeDef gpio = {0};

  HAL_GPIO_WritePin(port, pin, GPIO_PIN_RESET);
  gpio.Pin = pin;
  gpio.Mode = GPIO_MODE_OUTPUT_PP;
  gpio.Pull = GPIO_NOPULL;
  gpio.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(port, &gpio);
}

static void pins_low(void)
{
  pin_low(BUZZER_P_GPIO_Port, BUZZER_P_Pin);
  pin_low(BUZZER_N_GPIO_Port, BUZZER_N_Pin);
}

void purrgo_buzzer_init(void)
{
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();
  pins_low();
}

void purrgo_buzzer_tone_stop(void)
{
  if (s_tone_active)
  {
    if (s_tone_bridge)
    {
      (void)HAL_TIMEx_OCN_Stop(&htim16, TIM_CHANNEL_1);
    }
    (void)HAL_TIM_OC_Stop(&htim16, TIM_CHANNEL_1);
    (void)HAL_TIM_Base_DeInit(&htim16);
    s_tone_active = false;
    s_tone_bridge = false;
  }

  pins_low();
}

bool purrgo_buzzer_tone_start(uint32_t freq_hz, uint8_t duty_pct, bool bridge)
{
  if ((freq_hz < BUZZER_FREQ_MIN_HZ) || (freq_hz > BUZZER_FREQ_MAX_HZ) ||
      (duty_pct == 0U) || (duty_pct > 99U))
  {
    return false;
  }

  /* Повторный запуск заменяет предыдущий тон. */
  purrgo_buzzer_tone_stop();

  const uint32_t timer_hz = timer_clock_hz();
  const uint32_t ticks = timer_hz / freq_hz;

  if (ticks < 2U)
  {
    return false;
  }

  /* Счётчик 16-битный: при необходимости увеличиваем предделитель. */
  const uint32_t psc = (ticks - 1U) / 65536U;
  uint32_t arr = ticks / (psc + 1U);

  if (arr < 2U)
  {
    arr = 2U;
  }
  if (arr > 65536U)
  {
    arr = 65536U;
  }

  uint32_t ccr = (arr * duty_pct) / 100U;
  if (ccr == 0U)
  {
    ccr = 1U;
  }

  MX_TIM16_Init();
  /*
   * После MX_TIM16_Init() TIM16 уже инициализирован. С этого места любая ошибка
   * должна пройти через purrgo_buzzer_tone_stop(), чтобы выключить тактирование
   * и вернуть выводы в безопасное состояние.
   */
  s_tone_active = true;
  s_tone_bridge = bridge;

  __HAL_TIM_SET_PRESCALER(&htim16, psc);
  __HAL_TIM_SET_AUTORELOAD(&htim16, arr - 1U);
  __HAL_TIM_SET_COMPARE(&htim16, TIM_CHANNEL_1, ccr);
  __HAL_TIM_SET_COUNTER(&htim16, 0U);
  htim16.Instance->EGR = TIM_EGR_UG;

  TIM_OC_InitTypeDef oc = {0};

  oc.OCMode = TIM_OCMODE_PWM1;
  oc.Pulse = ccr;
  oc.OCPolarity = TIM_OCPOLARITY_HIGH;
  oc.OCNPolarity = TIM_OCNPOLARITY_HIGH;
  oc.OCFastMode = TIM_OCFAST_DISABLE;
  oc.OCIdleState = TIM_OCIDLESTATE_RESET;
  oc.OCNIdleState = TIM_OCNIDLESTATE_RESET;

  if (HAL_TIM_OC_ConfigChannel(&htim16, &oc, TIM_CHANNEL_1) != HAL_OK)
  {
    purrgo_buzzer_tone_stop();
    return false;
  }

  if (!bridge)
  {
    /* PB6 остаётся GPIO-выходом Low, работает только PA6. */
    pin_low(BUZZER_N_GPIO_Port, BUZZER_N_Pin);
  }

  if (HAL_TIM_OC_Start(&htim16, TIM_CHANNEL_1) != HAL_OK)
  {
    purrgo_buzzer_tone_stop();
    return false;
  }

  if (bridge && (HAL_TIMEx_OCN_Start(&htim16, TIM_CHANNEL_1) != HAL_OK))
  {
    purrgo_buzzer_tone_stop();
    return false;
  }

  return true;
}

bool purrgo_buzzer_beep(uint32_t freq_hz, uint8_t duty_pct, uint32_t ms, bool bridge)
{
  if ((ms == 0U) || (ms > BUZZER_MS_MAX) || !purrgo_buzzer_tone_start(freq_hz, duty_pct, bridge))
  {
    return false;
  }

  HAL_Delay(ms);
  purrgo_buzzer_tone_stop();
  return true;
}

/* Режим вывода по MODER: in, out, af, an. */
static const char *pin_mode_name(const GPIO_TypeDef *port, uint32_t pin_idx)
{
  static const char *const names[4] = {"in", "out", "af", "an"};

  return names[(port->MODER >> (pin_idx * 2U)) & 3U];
}

void purrgo_buzzer_log_pins(void)
{
  purrgo_log("BUZZER pins: PA6=%s/%d PB6=%s/%d TIM16=%s", pin_mode_name(BUZZER_P_GPIO_Port, 6U),
             (int)HAL_GPIO_ReadPin(BUZZER_P_GPIO_Port, BUZZER_P_Pin), pin_mode_name(BUZZER_N_GPIO_Port, 6U),
             (int)HAL_GPIO_ReadPin(BUZZER_N_GPIO_Port, BUZZER_N_Pin),
             (__HAL_RCC_TIM16_IS_CLK_ENABLED() != 0U) ? "on" : "off");
}
