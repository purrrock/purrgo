/*
 * microSD по SPI2 с питанием через ключ. См. sd_drv.h.
 */
#include "sd_drv.h"

#include "ff.h"
#include "diskio.h"
#include "log.h"
#include "main.h"
#include "sd_spi.h"
#include "spi.h"

#include <stddef.h>

/* Инициализация карты: не быстрее 400 кГц, PCLK1 = MSIS 4 МГц / 16 = 250 кГц. */
#define SD_SPI_PRESCALER_INIT SPI_BAUDRATEPRESCALER_16
/* После идентификации карты: 4 МГц / 2 = 2 МГц (скорость на этом этапе не важна). */
#define SD_SPI_PRESCALER_RUN  SPI_BAUDRATEPRESCALER_2

/* Таймаут одного обмена, мс (512 байт на 250 кГц - около 16 мс). */
#define SD_SPI_TIMEOUT_MS 1000U

/* Порция обмена, когда одна из сторон (tx или rx) не задана: 0xFF вместо данных и приём в никуда. */
#define SD_XFER_CHUNK 64U

static sd_spi_t s_card;
static bool s_on;           /* питание подано и sd_spi_init() прошёл */
static bool s_off_known;    /* s_off_at_ms заполнен */
static uint32_t s_off_at_ms;

static uint8_t s_ff[SD_XFER_CHUNK];
static uint8_t s_sink[SD_XFER_CHUNK];

/* ------------------------------------------------------------------------------------------------------------------ */
/* Выводы                                                                                                             */
/* ------------------------------------------------------------------------------------------------------------------ */

static void pin_analog(GPIO_TypeDef *port, uint16_t pin)
{
  GPIO_InitTypeDef g = {0};

  g.Pin = pin;
  g.Mode = GPIO_MODE_ANALOG;
  g.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(port, &g);
}

/* CS: выход Push-Pull, сначала уровень High, потом режим (без короткого Low на CS). */
static void cs_output_high(void)
{
  GPIO_InitTypeDef g = {0};

  HAL_GPIO_WritePin(SD_CS_GPIO_Port, SD_CS_Pin, GPIO_PIN_SET);
  g.Pin = SD_CS_Pin;
  g.Mode = GPIO_MODE_OUTPUT_PP;
  g.Pull = GPIO_NOPULL;
  g.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
  HAL_GPIO_Init(SD_CS_GPIO_Port, &g);
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* SPI2                                                                                                               */
/* ------------------------------------------------------------------------------------------------------------------ */

/* SPI2 с заданным делителем: DeInit (выводы PB13..PB15 в Analog), делитель, Init (выводы снова в AF). */
static void spi_set_prescaler(uint32_t prescaler)
{
  if ((hspi2.State != HAL_SPI_STATE_RESET) && (hspi2.Init.BaudRatePrescaler == prescaler))
  {
    return;
  }
  if (hspi2.State != HAL_SPI_STATE_RESET)
  {
    (void)HAL_SPI_DeInit(&hspi2);
  }
  hspi2.Init.BaudRatePrescaler = prescaler;
  if (HAL_SPI_Init(&hspi2) != HAL_OK)
  {
    Error_Handler();
  }
}

static void spi_close(void)
{
  if (hspi2.State != HAL_SPI_STATE_RESET)
  {
    (void)HAL_SPI_DeInit(&hspi2);   /* MspDeInit: тактирование SPI2 отключено, PB13..PB15 в Analog */
  }
}

static void port_cs(bool select, void *ctx)
{
  (void)ctx;
  HAL_GPIO_WritePin(SD_CS_GPIO_Port, SD_CS_Pin, select ? GPIO_PIN_RESET : GPIO_PIN_SET);
}

static bool port_xfer(const uint8_t *tx, uint8_t *rx, size_t len, void *ctx)
{
  (void)ctx;

  if ((tx != NULL) && (rx != NULL))
  {
    return (len <= 0xFFFFU) && (HAL_SPI_TransmitReceive(&hspi2, tx, rx, (uint16_t)len, SD_SPI_TIMEOUT_MS) == HAL_OK);
  }
  while (len > 0U)
  {
    const uint16_t n = (uint16_t)((len > SD_XFER_CHUNK) ? SD_XFER_CHUNK : len);

    if (HAL_SPI_TransmitReceive(&hspi2, (tx != NULL) ? tx : s_ff, (rx != NULL) ? rx : s_sink, n, SD_SPI_TIMEOUT_MS) != HAL_OK)
    {
      return false;
    }
    if (tx != NULL)
    {
      tx += n;
    }
    if (rx != NULL)
    {
      rx += n;
    }
    len -= n;
  }
  return true;
}

static uint32_t port_tick(void *ctx)
{
  (void)ctx;
  return HAL_GetTick();
}

static void port_fast(void *ctx)
{
  (void)ctx;
  spi_set_prescaler(SD_SPI_PRESCALER_RUN);
}

static const sd_spi_port_t s_port = {
  .cs = port_cs,
  .xfer = port_xfer,
  .tick_ms = port_tick,
  .set_fast = port_fast,
  .ctx = NULL,
  .cycles = NULL,
  .set_hs = NULL,
};

/* ------------------------------------------------------------------------------------------------------------------ */
/* Питание                                                                                                            */
/* ------------------------------------------------------------------------------------------------------------------ */

void purrgo_sd_init(void)
{
  /* После сброса МК: PA4 Low (MX_GPIO_Init), линии в Analog. Карта могла остаться запитанной только в момент сброса,
   * поэтому отсчёт паузы перед включением идёт от старта. */
  HAL_GPIO_WritePin(SD_PWR_GPIO_Port, SD_PWR_Pin, GPIO_PIN_RESET);
  s_off_at_ms = HAL_GetTick();
  s_off_known = true;
  s_on = false;
}

bool purrgo_sd_power_on(void)
{
  if (s_on)
  {
    return true;
  }
  if (!s_off_known)
  {
    purrgo_sd_init();
  }

  /* Разность по модулю 2^32; при зазоре больше 60 с (timebase.h) лишь подождём лишнее, но не больше OFF_MIN. */
  const uint32_t off_ms = HAL_GetTick() - s_off_at_ms;
  if (off_ms < PURRGO_SD_POWER_OFF_MIN_MS)
  {
    HAL_Delay(PURRGO_SD_POWER_OFF_MIN_MS - off_ms);
  }

  HAL_GPIO_WritePin(SD_PWR_GPIO_Port, SD_PWR_Pin, GPIO_PIN_SET);
  HAL_Delay(PURRGO_SD_POWER_RAMP_MS);

  cs_output_high();
  spi_set_prescaler(SD_SPI_PRESCALER_INIT);   /* Init, если SPI2 выключен: выводы PB13..PB15 в AF */

  const sd_spi_res_t r = sd_spi_init(&s_card, &s_port);
  if (r != SD_SPI_OK)
  {
    purrgo_log("SD: init failed (%d)", (int)r);
    s_on = true;            /* линии и ключ в рабочем состоянии: power_off() снимет их по порядку */
    purrgo_sd_power_off();
    return false;
  }
  s_on = true;
  return true;
}

void purrgo_sd_power_off(void)
{
  if (s_card.initialized)
  {
    (void)sd_spi_sync(&s_card);    /* не снимать питание посреди записи блока */
  }
  sd_spi_deinit(&s_card);
  spi_close();
  pin_analog(SD_CS_GPIO_Port, SD_CS_Pin);
  HAL_GPIO_WritePin(SD_PWR_GPIO_Port, SD_PWR_Pin, GPIO_PIN_RESET);
  s_off_at_ms = HAL_GetTick();
  s_off_known = true;
  s_on = false;
}

bool purrgo_sd_is_on(void)
{
  return s_on;
}

int purrgo_sd_detect_level(void)
{
  GPIO_InitTypeDef g = {0};

  if (!s_on)
  {
    return -1;
  }
  g.Pin = Detect_SD_Pin;
  g.Mode = GPIO_MODE_INPUT;
  g.Pull = GPIO_PULLUP;
  HAL_GPIO_Init(Detect_SD_GPIO_Port, &g);
  HAL_Delay(1);
  const int level = (HAL_GPIO_ReadPin(Detect_SD_GPIO_Port, Detect_SD_Pin) == GPIO_PIN_SET) ? 1 : 0;
  pin_analog(Detect_SD_GPIO_Port, Detect_SD_Pin);
  return level;
}

/* Режим вывода по MODER: in, out, af, an. */
static const char *pin_mode_name(const GPIO_TypeDef *port, uint32_t pin_idx)
{
  static const char *const names[4] = {"in", "out", "af", "an"};

  return names[(port->MODER >> (pin_idx * 2U)) & 3U];
}

void purrgo_sd_log_pins(void)
{
  purrgo_log("SD pins: PA4=%s/%d PB10=%s PB12=%s PB13=%s PB14=%s PB15=%s SPI2=%s", pin_mode_name(GPIOA, 4U),
             (int)HAL_GPIO_ReadPin(SD_PWR_GPIO_Port, SD_PWR_Pin), pin_mode_name(GPIOB, 10U), pin_mode_name(GPIOB, 12U),
             pin_mode_name(GPIOB, 13U), pin_mode_name(GPIOB, 14U), pin_mode_name(GPIOB, 15U),
             (hspi2.State == HAL_SPI_STATE_RESET) ? "off" : "on");
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Диск FatFs (pdrv = 0). Инициализация карты - purrgo_sd_power_on(), поэтому disk_initialize() только сообщает статус.   */
/* ------------------------------------------------------------------------------------------------------------------ */

DSTATUS disk_status(BYTE pdrv)
{
  return ((pdrv == 0U) && s_on && s_card.initialized) ? 0U : STA_NOINIT;
}

DSTATUS disk_initialize(BYTE pdrv)
{
  return disk_status(pdrv);
}

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count)
{
  if ((pdrv != 0U) || !s_on)
  {
    return RES_NOTRDY;
  }
  return (sd_spi_read(&s_card, buff, (uint32_t)sector, count) == SD_SPI_OK) ? RES_OK : RES_ERROR;
}

DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count)
{
  if ((pdrv != 0U) || !s_on)
  {
    return RES_NOTRDY;
  }
  return (sd_spi_write(&s_card, buff, (uint32_t)sector, count) == SD_SPI_OK) ? RES_OK : RES_ERROR;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
  if ((pdrv != 0U) || !s_on)
  {
    return RES_NOTRDY;
  }
  switch (cmd)
  {
    case CTRL_SYNC:
      return (sd_spi_sync(&s_card) == SD_SPI_OK) ? RES_OK : RES_ERROR;
    case GET_SECTOR_COUNT:
      *(LBA_t *)buff = (LBA_t)s_card.sector_count;
      return RES_OK;
    case GET_SECTOR_SIZE:
      *(WORD *)buff = (WORD)SD_SPI_BLOCK_SIZE;
      return RES_OK;
    case GET_BLOCK_SIZE:
      *(DWORD *)buff = 1U;
      return RES_OK;
    default:
      return RES_PARERR;
  }
}

/* Метка времени файлов: часов в проекте пока нет, фиксированная дата 06.12.2026 00:00:00 (FF_FS_NORTC = 0). */
DWORD get_fattime(void)
{
  return ((DWORD)(2026U - 1980U) << 25) | ((DWORD)12U << 21) | ((DWORD)6U << 16);
}
