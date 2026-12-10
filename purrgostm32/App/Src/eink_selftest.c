/*
 * Шаг 6.2: проверка дисплея. См. eink_selftest.h.
 */
#include "eink_selftest.h"

#if PURRGO_STAGE6_EINK_TEST

#include "epd4g.h"
#include "hat_power.h"
#include "log.h"
#include "main.h"
#include "spi.h"

#include <stdbool.h>
#include <string.h>

#define BAND_ROWS (EPD4G_HEIGHT / 4)   /* 66 строк на полосу */
#define FRAME_PX  4                    /* ширина чёрной рамки */

static uint8_t s_fb[EPD4G_FB_BYTES];

/* Пиксель кадра: 2 бита, первый пиксель байта в старших битах (формат epd4g). */
static void set_px(int x, int y, uint8_t level)
{
  const uint32_t idx = (uint32_t)y * EPD4G_FB_STRIDE + ((uint32_t)x >> 2);
  const uint32_t shift = 6U - 2U * ((uint32_t)x & 3U);

  s_fb[idx] = (uint8_t)((s_fb[idx] & ~(3U << shift)) | ((uint32_t)level << shift));
}

static void draw_pattern(void)
{
  static const uint8_t levels[4] = {EPD4G_BLACK, EPD4G_DARK, EPD4G_LIGHT, EPD4G_WHITE};

  for (int y = 0; y < EPD4G_HEIGHT; y++)
  {
    const uint8_t level = levels[(y / BAND_ROWS) & 3];
    const uint8_t byte = (uint8_t)((level << 6) | (level << 4) | (level << 2) | level);

    memset(&s_fb[(uint32_t)y * EPD4G_FB_STRIDE], byte, EPD4G_FB_STRIDE);
  }
  for (int i = 0; i < FRAME_PX; i++)
  {
    for (int x = 0; x < EPD4G_WIDTH; x++)
    {
      set_px(x, i, EPD4G_BLACK);
      set_px(x, EPD4G_HEIGHT - 1 - i, EPD4G_BLACK);
    }
    for (int y = 0; y < EPD4G_HEIGHT; y++)
    {
      set_px(i, y, EPD4G_BLACK);
      set_px(EPD4G_WIDTH - 1 - i, y, EPD4G_BLACK);
    }
  }
}

void purrgo_eink_selftest(void)
{
  const uint32_t t0 = HAL_GetTick();

  draw_pattern();
  purrgo_hat_wake_lines();
  purrgo_log("EINK test: HAT awake, SPI1 divider /%lu", (unsigned long)(2UL << (hspi1.Init.BaudRatePrescaler >> 28)));

  purrgo_log("EINK test: SYSCLK=%lu BUSY=%d before init", (unsigned long)HAL_RCC_GetSysClockFreq(),
             (int)HAL_GPIO_ReadPin(EINK_BUSY_GPIO_Port, EINK_BUSY_Pin));
  const int rc_init = epd4g_init();
  const uint32_t t_init = HAL_GetTick();
  purrgo_log("EINK test: init rc=%d (%lu ms)", rc_init, (unsigned long)(t_init - t0));

  purrgo_log("EINK test: BUSY=%d after init", (int)HAL_GPIO_ReadPin(EINK_BUSY_GPIO_Port, EINK_BUSY_Pin));

  int rc_full = EPD4G_ERR_NOT_INIT;
  if (rc_init == EPD4G_OK)
  {
    rc_full = epd4g_full(s_fb, EPD4G_FULL_FAST);
  }
  const uint32_t t_full = HAL_GetTick();
  purrgo_log("EINK test: full rc=%d (%lu ms)", rc_full, (unsigned long)(t_full - t_init));

  /*
   * Шаг 6.3: что делать с панелью и линиями после кадра (PURRGO_STAGE6_EINK_SLEEP, см. eink_selftest.h).
   * Аналог панели выключается до сна линий (правило hat_power.h). После ошибки состояние аналога неизвестно.
   */
  const bool ok = (rc_init == EPD4G_OK) && (rc_full == EPD4G_OK);
  int rc_off;

#if (PURRGO_STAGE6_EINK_SLEEP == 1) || (PURRGO_STAGE6_EINK_SLEEP == 2)
  rc_off = ok ? epd4g_sleep() : epd4g_force_power_off();      /* питание аналога снято + команда deep sleep */
  purrgo_log("EINK test: deep sleep rc=%d (%lu ms)", rc_off, (unsigned long)(HAL_GetTick() - t_full));
#else
  rc_off = ok ? epd4g_power_off() : epd4g_force_power_off();  /* только питание аналога */
  purrgo_log("EINK test: power off rc=%d (%lu ms)", rc_off, (unsigned long)(HAL_GetTick() - t_full));
#endif

#if (PURRGO_STAGE6_EINK_SLEEP == 0) || (PURRGO_STAGE6_EINK_SLEEP == 1)
  purrgo_hat_sleep_lines();                                   /* RST = Low, SPI1 выключен, линии Low, BUSY analog */
#else
  /* Варианты 2 и 3: HAT остаётся «проснувшимся» (RST, CS, DC = High, SPI1 включён): цена этого в токе простоя. */
#endif
  purrgo_log("EINK test: sleep variant %d", PURRGO_STAGE6_EINK_SLEEP);
  purrgo_hat_log_pins();
  purrgo_log("EINK test: total %lu ms", (unsigned long)(HAL_GetTick() - t0));
}

#else

void purrgo_eink_selftest(void)
{
}

#endif /* PURRGO_STAGE6_EINK_TEST */
