/*
 * Сон HAT дисплея: линии и SPI1. См. hat_power.h.
 */
#include "hat_power.h"

#include "main.h"
#include "spi.h"

/* SCK и MOSI в CubeMX без меток (их задаёт HAL_SPI_MspInit): PA5, PA7. */
#define HAT_SCK_PORT  GPIOA
#define HAT_SCK_PIN   GPIO_PIN_5
#define HAT_MOSI_PORT GPIOA
#define HAT_MOSI_PIN  GPIO_PIN_7

static bool     s_asleep;
static uint32_t s_prescaler;      /* делитель SPI1 на момент сна: MX_SPI1_Init() вернул бы значение CubeMX */

static void pin_out(GPIO_TypeDef *port, uint32_t pin, GPIO_PinState level)
{
    GPIO_InitTypeDef gpio = {0};

    HAL_GPIO_WritePin(port, pin, level);   /* уровень до включения выхода: без выброса */
    gpio.Pin = pin;
    gpio.Mode = GPIO_MODE_OUTPUT_PP;
    gpio.Pull = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(port, &gpio);
}

static void pin_analog(GPIO_TypeDef *port, uint32_t pin)
{
    GPIO_InitTypeDef gpio = {0};

    gpio.Pin = pin;
    gpio.Mode = GPIO_MODE_ANALOG;
    gpio.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(port, &gpio);
}

static void busy_input(void)
{
    GPIO_InitTypeDef gpio = {0};

    gpio.Pin = EINK_BUSY_Pin;              /* как в CubeMX (gpio.c) */
    gpio.Mode = GPIO_MODE_INPUT;
    gpio.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(EINK_BUSY_GPIO_Port, &gpio);
}

void purrgo_hat_sleep_lines(void)
{
    if (s_asleep)
    {
        return;
    }

    s_prescaler = hspi1.Init.BaudRatePrescaler;

    pin_out(EINK_RST_GPIO_Port, EINK_RST_Pin, GPIO_PIN_RESET);   /* первым: дальше ни одна линия не в 1 */
    (void)HAL_SPI_DeInit(&hspi1);                                /* SPI1 без тактирования, SCK/MOSI -> analog */
    pin_out(HAT_SCK_PORT, HAT_SCK_PIN, GPIO_PIN_RESET);
    pin_out(HAT_MOSI_PORT, HAT_MOSI_PIN, GPIO_PIN_RESET);
    pin_out(EINK_DC_GPIO_Port, EINK_DC_Pin, GPIO_PIN_RESET);
    pin_out(EINK_CS_GPIO_Port, EINK_CS_Pin, GPIO_PIN_RESET);
    pin_analog(EINK_BUSY_GPIO_Port, EINK_BUSY_Pin);
    s_asleep = true;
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
    MX_SPI1_Init();                        /* тактирование SPI1, SCK/MOSI в AF5 */
    if (hspi1.Init.BaudRatePrescaler != s_prescaler)
    {
        hspi1.Init.BaudRatePrescaler = s_prescaler;   /* делитель, выбранный display_eink_init() */
        (void)HAL_SPI_Init(&hspi1);
    }
    busy_input();
    s_asleep = false;
}

bool purrgo_hat_asleep(void)
{
    return s_asleep;
}
