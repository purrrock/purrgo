/*
 * Шаг 9.1.7: проверка display_hal. См. display_selftest.h.
 */
#include "display_selftest.h"

#if PURRGO_STAGE9_DISPLAY_TEST

#include "purrgo/boot_banner.h"
#include "purrgo/display_hal.h"
#include "purrgo/gfx_rect.h"
#include "purrgo/gfx_renderer.h"

#include "display_port.h"
#include "eink.h"
#include "hat_power.h"
#include "log.h"
#include "main.h"

#define BAND_ROWS (PURRGO_DISPLAY_HEIGHT / 4)
#define FRAME_PX  4

static gfx_context_t s_gfx;

#if PURRGO_STAGE9_DISPLAY_TEST >= 2
/* Четыре горизонтальные полосы (чёрная, тёмно-серая, светло-серая, белая) с чёрной рамкой по краю. */
static void draw_pattern(void)
{
  static const gfx_color_t levels[4] = {0, 1, 2, 3};

  gfx_reset_clip(&s_gfx);
  for (int i = 0; i < 4; i++)
  {
    gfx_set_color(&s_gfx, levels[i], levels[i]);
    gfx_fill_rect(&s_gfx, 0, (int16_t)(i * BAND_ROWS), PURRGO_DISPLAY_WIDTH, BAND_ROWS);
  }
  gfx_set_color(&s_gfx, 0, 3);
  for (int i = 0; i < FRAME_PX; i++)
  {
    gfx_draw_rect(&s_gfx, (int16_t)i, (int16_t)i, (int16_t)(PURRGO_DISPLAY_WIDTH - 2 * i),
                  (int16_t)(PURRGO_DISPLAY_HEIGHT - 2 * i));
  }
}
#endif

/* Показать кадр и дождаться конца; в лог время и результат. */
static void show(const char *what, bool via_region)
{
  const uint32_t t0 = HAL_GetTick();

  if (via_region)
  {
    display_refresh_region(0, 0, PURRGO_DISPLAY_WIDTH, PURRGO_DISPLAY_HEIGHT);
    display_flush();
  }
  else
  {
    display_refresh();
  }
  const bool ok = purrgo_eink_wait();

  purrgo_log("Display test: %s %s (%lu ms)", what, ok ? "ok" : "FAILED", (unsigned long)(HAL_GetTick() - t0));
}

void purrgo_display_selftest(void)
{
  purrgo_display_init();
  if (!purrgo_display_gfx_init(&s_gfx))
  {
    purrgo_log("Display test: gfx_init FAILED");
    return;
  }

  /* Первый кадр ядра: загрузочный баннер, 4 gray. */
  display_set_mode(DISPLAY_MODE_GRAY4);
  purrgo_boot_banner_render(&s_gfx);
  show("boot banner", false);
  purrgo_log("Display test: banner %s %s%s", purrgo_boot_version(), purrgo_boot_revision(),
             purrgo_boot_is_debug() ? " (Debug)" : "");

#if PURRGO_STAGE9_DISPLAY_TEST >= 2
  draw_pattern();
  display_set_mode(DISPLAY_MODE_MONO);
  show("pattern 1-bit", false);

  draw_pattern();
  show("pattern 1-bit via region+flush", true);

  draw_pattern();
  display_set_mode(DISPLAY_MODE_GRAY4);
  show("pattern 4-gray", false);

  const uint32_t t0 = HAL_GetTick();

  display_sleep();
  purrgo_log("Display test: display_sleep (%lu ms)", (unsigned long)(HAL_GetTick() - t0));
  purrgo_hat_log_pins();
#else
  purrgo_log("Display test: frame sent, HAT sleeps after %u ms idle", (unsigned)PURRGO_EINK_SLEEP_AFTER_MS);
#endif
}

#endif /* PURRGO_STAGE9_DISPLAY_TEST */
