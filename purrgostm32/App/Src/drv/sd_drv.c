/*
 * microSD по SPI2 с питанием через ключ. См. sd_drv.h.
 */
#include "sd_drv.h"

#include "clock.h"
#include "ff.h"
#include "diskio.h"
#include "log.h"
#include "main.h"
#include "sd_spi.h"
#include "spi.h"

#include <stddef.h>
#include <string.h>

/* Инициализация карты - не быстрее 400 кГц (4 МГц / 16 = 250 кГц, 80 МГц / 256 = 312 кГц). */
#define SD_SPI_MAX_HZ_INIT 400000U
/* После идентификации карты: не быстрее 20 МГц, как в старом проекте (4 МГц / 2 = 2 МГц, 80 МГц / 4 = 20 МГц). */
#define SD_SPI_MAX_HZ_RUN  20000000U

/* Таймаут одного обмена, мс (512 байт на 250 кГц - около 16 мс). */
#define SD_SPI_TIMEOUT_MS 1000U

/* Порция обмена, когда одна из сторон (tx или rx) не задана: 0xFF вместо данных и приём в никуда. */
#define SD_XFER_CHUNK 64U

static sd_spi_t s_card;
static bool s_on;           /* питание подано и sd_spi_init() прошёл */
static bool s_off_known;    /* s_off_at_ms заполнен */
static uint32_t s_off_at_ms;

static uint8_t s_ff[SD_XFER_CHUNK] __attribute__((unused));     /* только для HAL-обмена */
static uint8_t s_sink[SD_XFER_CHUNK] __attribute__((unused));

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

/* Выход Push-Pull: сначала уровень, потом режим (без короткого выброса на линии). */
static void pin_output(GPIO_TypeDef *port, uint16_t pin, GPIO_PinState level)
{
  GPIO_InitTypeDef g = {0};

  HAL_GPIO_WritePin(port, pin, level);
  g.Pin = pin;
  g.Mode = GPIO_MODE_OUTPUT_PP;
  g.Pull = GPIO_NOPULL;
  g.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
  HAL_GPIO_Init(port, &g);
}

/* Detect_SD: вход с подтяжкой к питанию МК (как в старом sd_card.c, gpio_detect_input()). */
static void pin_detect_input(void)
{
  GPIO_InitTypeDef g = {0};

  g.Pin = Detect_SD_Pin;
  g.Mode = GPIO_MODE_INPUT;
  g.Pull = GPIO_PULLUP;
  HAL_GPIO_Init(Detect_SD_GPIO_Port, &g);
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

static uint32_t spi_prescaler(uint32_t max_hz)
{
  return purrgo_clock_spi_prescaler(HAL_RCC_GetPCLK1Freq(), max_hz);
}

void purrgo_sd_clock_changed(void)
{
  if (hspi2.State == HAL_SPI_STATE_RESET)
  {
    return;   /* SPI2 выключен: делитель посчитается при включении */
  }
  /* Без DeInit: выводы остаются в AF, HAL_SPI_Init() только перезаписывает регистры. */
  hspi2.Init.BaudRatePrescaler = spi_prescaler(s_card.initialized ? SD_SPI_MAX_HZ_RUN : SD_SPI_MAX_HZ_INIT);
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

/* Обмен через HAL (эталон для сверки и запасной вариант при PURRGO_SD_SPI_FAST_XFER = 0). */
__attribute__((unused)) static bool xfer_hal(const uint8_t *tx, uint8_t *rx, size_t len)
{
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

#if PURRGO_SD_SPI_FAST_XFER
/*
 * Обмен напрямую через регистры SPI2 (SPI v2 в STM32U5), перенесён из старого проекта (old-stm32-final:stm32/port/storage/sd_card.c,
 * xfer_fast) без изменений алгоритма. Одна транзакция = TSIZE + SPE + CSTART, конец - флаг EOT. Блок len >= 16 и
 * кратный 4 идёт 32-битными обращениями (порог FIFO 4 кадра), остальное побайтно. В полёте не больше 12 байт
 * (FIFO 16 байт), поэтому переполнения RX нет. HAL-состояние hspi2 не трогается (остаётся READY).
 */
static bool xfer_fast(const uint8_t *tx, uint8_t *rx, size_t len)
{
  SPI_TypeDef *const spi = hspi2.Instance;
  const bool wide = (len >= 16U) && ((len & 3U) == 0U);
  const size_t total = wide ? (len >> 2) : len;
  const size_t max_inflight = wide ? 3U : 8U;
  size_t sent = 0U;
  size_t got = 0U;
  bool ok = true;
  const uint32_t t0 = HAL_GetTick();

  /* Порог FIFO и размер транзакции меняются только при выключенном SPI. */
  MODIFY_REG(spi->CFG1, SPI_CFG1_FTHLV, wide ? SPI_FIFO_THRESHOLD_04DATA : SPI_FIFO_THRESHOLD_01DATA);
  MODIFY_REG(spi->CR2, SPI_CR2_TSIZE, (uint32_t)len);
  SET_BIT(spi->CR1, SPI_CR1_SPE);
  SET_BIT(spi->CR1, SPI_CR1_CSTART);

  while (got < total)
  {
    const uint32_t sr = spi->SR;
    bool progress = false;

    if ((sent < total) && ((sent - got) < max_inflight) && ((sr & SPI_SR_TXP) != 0U))
    {
      if (wide)
      {
        uint32_t w = 0xFFFFFFFFUL;

        if (tx != NULL)
        {
          memcpy(&w, tx + (sent << 2), sizeof w);
        }
        *(__IO uint32_t *)&spi->TXDR = w;
      }
      else
      {
        *(__IO uint8_t *)&spi->TXDR = (tx != NULL) ? tx[sent] : 0xFFU;
      }
      sent++;
      progress = true;
    }

    if ((sr & SPI_SR_RXP) != 0U)
    {
      if (wide)
      {
        const uint32_t w = *(__IO uint32_t *)&spi->RXDR;

        if (rx != NULL)
        {
          memcpy(rx + (got << 2), &w, sizeof w);
        }
      }
      else
      {
        const uint8_t b = *(__IO uint8_t *)&spi->RXDR;

        if (rx != NULL)
        {
          rx[got] = b;
        }
      }
      got++;
      progress = true;
    }

    if (!progress && ((HAL_GetTick() - t0) >= SD_SPI_TIMEOUT_MS))
    {
      ok = false;
      break;
    }
  }

  if (ok)
  {
    while ((spi->SR & SPI_SR_EOT) == 0U)
    {
      if ((HAL_GetTick() - t0) >= SD_SPI_TIMEOUT_MS)
      {
        ok = false;
        break;
      }
    }
  }

  if ((spi->SR & (SPI_SR_OVR | SPI_SR_UDR)) != 0U)
  {
    ok = false;
  }

  spi->IFCR = SPI_IFCR_EOTC | SPI_IFCR_TXTFC | SPI_IFCR_OVRC | SPI_IFCR_UDRC | SPI_IFCR_MODFC | SPI_IFCR_SUSPC;
  CLEAR_BIT(spi->CR1, SPI_CR1_SPE);
  return ok;
}
#endif /* PURRGO_SD_SPI_FAST_XFER */

static bool port_xfer(const uint8_t *tx, uint8_t *rx, size_t len, void *ctx)
{
  (void)ctx;

#if PURRGO_SD_SPI_FAST_XFER
  bool ok = true;

  while (ok && (len > 0U))
  {
    const size_t n = (len > SD_SPI_BLOCK_SIZE) ? (size_t)SD_SPI_BLOCK_SIZE : len;

    ok = xfer_fast(tx, rx, n);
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
  return ok;
#else
  return xfer_hal(tx, rx, len);
#endif
}

static uint32_t port_tick(void *ctx)
{
  (void)ctx;
  return HAL_GetTick();
}

static void port_fast(void *ctx)
{
  (void)ctx;
  spi_set_prescaler(spi_prescaler(SD_SPI_MAX_HZ_RUN));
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

/* Detect_SD на последней попытке включения (до снятия питания при неудаче); по умолчанию - карта на месте. */
static bool s_card_seen = true;


/* Detect_SD (PB10) должен быть входом с подтяжкой: вызывается между включением ключа и снятием питания. */
static bool detect_card_seen(void)
{
#if PURRGO_SD_DETECT_ACTIVE_HIGH == 2
  return true;
#else
  const GPIO_PinState level = HAL_GPIO_ReadPin(Detect_SD_GPIO_Port, Detect_SD_Pin);

  return (level == GPIO_PIN_SET) == (PURRGO_SD_DETECT_ACTIVE_HIGH != 0);
#endif
}

bool purrgo_sd_card_seen(void)
{
  if (s_on)
  {
    s_card_seen = detect_card_seen();   /* карта под питанием: PB10 - вход с подтяжкой */
  }
  return s_card_seen;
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

  /* Как в старом sd_power.c (SD_PINS_IDLE): до включения SPI линии - обычные выходы в состоянии покоя: CS = High,
   * MOSI = High, SCK = Low, MISO в Analog, Detect_SD - вход с подтяжкой. Затем HAL_SPI_Init() переводит PB13..PB15 в AF. */
  spi_close();
  pin_output(SD_CS_GPIO_Port, SD_CS_Pin, GPIO_PIN_SET);
  pin_output(SD_MOSI_GPIO_Port, SD_MOSI_Pin, GPIO_PIN_SET);
  pin_output(SD_SCK_GPIO_Port, SD_SCK_Pin, GPIO_PIN_RESET);
  pin_analog(SD_MISO_GPIO_Port, SD_MISO_Pin);
  pin_detect_input();
  spi_set_prescaler(spi_prescaler(SD_SPI_MAX_HZ_INIT));

  const sd_spi_res_t r = sd_spi_init(&s_card, &s_port);
  s_card_seen = detect_card_seen();   /* до снятия питания: потом PB10 уходит в Analog */
  if (r != SD_SPI_OK)
  {
    purrgo_log("SD: init failed (%d), Detect_SD=%d MISO=%d SPI2 CR1=%08lX CFG1=%08lX CFG2=%08lX SR=%08lX", (int)r,
               (int)HAL_GPIO_ReadPin(Detect_SD_GPIO_Port, Detect_SD_Pin), (int)HAL_GPIO_ReadPin(SD_MISO_GPIO_Port, SD_MISO_Pin),
               (unsigned long)SPI2->CR1, (unsigned long)SPI2->CFG1, (unsigned long)SPI2->CFG2, (unsigned long)SPI2->SR);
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
  /* Парковка линий (старый sd_power.c, SD_PINS_PARKED), пока ключ ещё включён: SCK и MOSI выходами в Low, MISO и CS в
   * Analog (CS в High запитал бы обесточенную карту через подтяжку DAT3 на модуле). Выводы переходят из AF в GPIO,
   * поэтому сначала выключается SPI2. */
  spi_close();
  pin_output(SD_SCK_GPIO_Port, SD_SCK_Pin, GPIO_PIN_RESET);
  pin_output(SD_MOSI_GPIO_Port, SD_MOSI_Pin, GPIO_PIN_RESET);
  pin_analog(SD_MISO_GPIO_Port, SD_MISO_Pin);
  pin_analog(SD_CS_GPIO_Port, SD_CS_Pin);
  pin_analog(Detect_SD_GPIO_Port, Detect_SD_Pin);   /* подтяжка PB10 подпитывала бы обесточенную карту */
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
  if (!s_on)
  {
    return -1;
  }
  /* Пока карта включена, PB10 - вход с подтяжкой (purrgo_sd_power_on), в Analog он уходит в purrgo_sd_power_off. */
  return (HAL_GPIO_ReadPin(Detect_SD_GPIO_Port, Detect_SD_Pin) == GPIO_PIN_SET) ? 1 : 0;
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
