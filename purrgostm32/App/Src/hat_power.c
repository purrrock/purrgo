/*
 * Сон линий E-Ink HAT. См. hat_power.h.
 */
#include "hat_power.h"

#include "clock.h"
#include "log.h"
#include "main.h"
#include "spi.h"

/* SCK и MOSI в CubeMX заданы SPI1 (метки HAT_SCK и HA_MOSI в main.h), поэтому порты и выводы здесь явно: PA5, PA7. */
#define HAT_SCK_PORT  GPIOA
#define HAT_SCK_PIN   GPIO_PIN_5
#define HAT_MOSI_PORT GPIOA
#define HAT_MOSI_PIN  GPIO_PIN_7

/* Предел SPI дисплея (epd4g: <= 10 МГц): на 4 МГц это делитель /2, на 80 МГц - /8. */
/* -DPURRGO_HAT_SPI_MAX_HZ=2500000 - для поиска неисправности: тот же порядок частоты SPI, что на 4 МГц. */
#ifndef PURRGO_HAT_SPI_MAX_HZ
#define PURRGO_HAT_SPI_MAX_HZ 10000000U
#endif

static bool s_asleep;

void purrgo_hat_clock_changed(void)
{
  if (hspi1.State == HAL_SPI_STATE_RESET)
  {
    return;
  }
  hspi1.Init.BaudRatePrescaler = purrgo_clock_spi_prescaler(HAL_RCC_GetPCLK2Freq(), PURRGO_HAT_SPI_MAX_HZ);
  if (HAL_SPI_Init(&hspi1) != HAL_OK)
  {
    Error_Handler();
  }
}

/* Выход Push-Pull: сначала уровень, потом режим (без короткого выброса на линии). */
static void pin_out(GPIO_TypeDef *port, uint16_t pin, GPIO_PinState level)
{
  GPIO_InitTypeDef gpio = {0};

  HAL_GPIO_WritePin(port, pin, level);
  gpio.Pin = pin;
  gpio.Mode = GPIO_MODE_OUTPUT_PP;
  gpio.Pull = GPIO_NOPULL;
  gpio.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(port, &gpio);
}

static void pin_analog(GPIO_TypeDef *port, uint16_t pin)
{
  GPIO_InitTypeDef gpio = {0};

  gpio.Pin = pin;
  gpio.Mode = GPIO_MODE_ANALOG;
  gpio.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(port, &gpio);
}

void purrgo_hat_sleep_lines(void)
{
  if (s_asleep)
  {
    return;
  }

  pin_out(EINK_RST_GPIO_Port, EINK_RST_Pin, GPIO_PIN_RESET);   /* первым: дальше ни одна линия не в 1 */
  (void)HAL_SPI_DeInit(&hspi1);                                /* SPI1 без тактирования, SCK и MOSI -> analog */
  pin_out(HAT_SCK_PORT, HAT_SCK_PIN, GPIO_PIN_RESET);
  pin_out(HAT_MOSI_PORT, HAT_MOSI_PIN, GPIO_PIN_RESET);
  pin_out(EINK_DC_GPIO_Port, EINK_DC_Pin, GPIO_PIN_RESET);
  pin_out(EINK_CS_GPIO_Port, EINK_CS_Pin, GPIO_PIN_RESET);
  pin_analog(EINK_BUSY_GPIO_Port, EINK_BUSY_Pin);
  s_asleep = true;
}

static void busy_input(void)
{
  GPIO_InitTypeDef gpio = {0};

  gpio.Pin = EINK_BUSY_Pin;              /* как в CubeMX: обычный вход без подтяжки (на плате R3 10 кОм к GND) */
  gpio.Mode = GPIO_MODE_INPUT;
  gpio.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(EINK_BUSY_GPIO_Port, &gpio);
}

void purrgo_hat_wake_lines(void)
{
  if (!s_asleep)
  {
    return;
  }

  pin_out(EINK_CS_GPIO_Port, EINK_CS_Pin, GPIO_PIN_SET);
  pin_out(EINK_RST_GPIO_Port, EINK_RST_Pin, GPIO_PIN_SET);
  pin_out(EINK_DC_GPIO_Port, EINK_DC_Pin, GPIO_PIN_SET);
  MX_SPI1_Init();                        /* тактирование SPI1, SCK и MOSI в AF5 */
  purrgo_hat_clock_changed();            /* делитель CubeMX (/2) годится только для 4 МГц */
  busy_input();
  s_asleep = false;
}

bool purrgo_hat_asleep(void)
{
  return s_asleep;
}

/* Режим вывода по MODER: in, out, af, an. */
static const char *pin_mode_name(const GPIO_TypeDef *port, uint32_t pin_idx)
{
  static const char *const names[4] = {"in", "out", "af", "an"};

  return names[(port->MODER >> (pin_idx * 2U)) & 3U];
}

void purrgo_hat_log_pins(void)
{
  purrgo_log("HAT pins: RST=%s/%d SCK=%s/%d MOSI=%s/%d DC=%s/%d CS=%s/%d BUSY=%s SPI1=%s", pin_mode_name(GPIOB, 9U),
             (int)HAL_GPIO_ReadPin(EINK_RST_GPIO_Port, EINK_RST_Pin), pin_mode_name(GPIOA, 5U),
             (int)HAL_GPIO_ReadPin(HAT_SCK_PORT, HAT_SCK_PIN), pin_mode_name(GPIOA, 7U),
             (int)HAL_GPIO_ReadPin(HAT_MOSI_PORT, HAT_MOSI_PIN), pin_mode_name(GPIOB, 8U),
             (int)HAL_GPIO_ReadPin(EINK_DC_GPIO_Port, EINK_DC_Pin), pin_mode_name(GPIOB, 7U),
             (int)HAL_GPIO_ReadPin(EINK_CS_GPIO_Port, EINK_CS_Pin), pin_mode_name(GPIOB, 2U),
             (hspi1.State == HAL_SPI_STATE_RESET) ? "off" : "on");
}
