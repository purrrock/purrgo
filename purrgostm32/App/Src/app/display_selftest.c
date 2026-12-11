/*
 * Шаги 9.1.7-9.1.8: проверка display_hal. См. display_selftest.h.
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
#include "watchdog.h"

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

#if PURRGO_STAGE9_DISPLAY_TEST >= 3
#define MARK_PX    24   /* чёрный квадрат с белой окантовкой 2 px: виден на любой полосе */
#define MARK_STEPS 12   /* больше лимита частичных подряд (10): 11-е обновление станет полным */

static int16_t s_mark_x, s_mark_y;   /* где маркер на панели сейчас */

static void mark_pos(int step, int16_t *x, int16_t *y)
{
  *x = (int16_t)(8 + (step % 6) * 24);
  *y = (int16_t)(20 + (step % 5) * 44);
}

static void draw_marker(int16_t x, int16_t y)
{
  gfx_set_color(&s_gfx, 3, 3);
  gfx_fill_rect(&s_gfx, (int16_t)(x - 2), (int16_t)(y - 2), MARK_PX + 4, MARK_PX + 4);
  gfx_set_color(&s_gfx, 0, 0);
  gfx_fill_rect(&s_gfx, x, y, MARK_PX, MARK_PX);
}

/* Новый кадр: фон и маркер в позиции step; в display_refresh_region() уходит объединение старого и нового места. */
static void marker_step(const char *what, int step)
{
  int16_t nx;
  int16_t ny;

  mark_pos(step, &nx, &ny);
  draw_pattern();
  draw_marker(nx, ny);

  const int16_t x0 = (s_mark_x < nx) ? s_mark_x : nx;
  const int16_t y0 = (s_mark_y < ny) ? s_mark_y : ny;
  const int16_t x1 = (int16_t)(((s_mark_x > nx) ? s_mark_x : nx) + MARK_PX);
  const int16_t y1 = (int16_t)(((s_mark_y > ny) ? s_mark_y : ny) + MARK_PX);
  const uint32_t t0 = HAL_GetTick();

  display_refresh_region((int16_t)(x0 - 2), (int16_t)(y0 - 2), (int16_t)(x1 - x0 + 4), (int16_t)(y1 - y0 + 4));
  display_flush();
  const bool before_full = (purrgo_eink_partial_count() >= PURRGO_EINK_GRAY_PARTIALS_BEFORE_FULL);
  const bool ok = purrgo_eink_wait();

  purrgo_log("Display test: %s step %d %s (%lu ms), partials since full %u%s", what, step, ok ? "ok" : "FAILED",
             (unsigned long)(HAL_GetTick() - t0), (unsigned)purrgo_eink_partial_count(),
             before_full ? " (limit was reached: full refresh expected)" : "");
  s_mark_x = nx;
  s_mark_y = ny;
}

/* Дать драйверу время усыпить HAT; в лог пишется, спит ли он. Возвращает true, если заснул. */
static bool wait_hat_sleep(const char *what)
{
  const uint32_t t0 = HAL_GetTick();
  const uint32_t limit = PURRGO_EINK_SLEEP_AFTER_MS + 3000U;

  while (!purrgo_hat_asleep() && (HAL_GetTick() - t0) < limit)
  {
    purrgo_iwdg_refresh();
    purrgo_eink_poll();
    HAL_Delay(1);
  }
  purrgo_log("Display test: %s: HAT %s after %lu ms idle", what, purrgo_hat_asleep() ? "asleep" : "STILL AWAKE",
             (unsigned long)(HAL_GetTick() - t0));
  return purrgo_hat_asleep();
}

/* Серия частичных обновлений с движущимся маркером, затем ещё один шаг после сна HAT. */
static void partial_series(const char *what)
{
  int step = 1;   /* шаг 0 - позиция маркера в базовом кадре */

  for (; step <= MARK_STEPS; step++)
  {
    marker_step(what, step);
  }
  (void)wait_hat_sleep(what);
  marker_step(what, step);   /* первое обновление после сна HAT: init (4 gray) или restore (1 bit) без вспышки */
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

#if PURRGO_STAGE9_DISPLAY_TEST >= 3
  /* 9.1.8: частичные обновления. Сначала 4 gray, потом 1 bit; в каждом режиме 12 шагов подряд (лимит 10: 11-й и 12-й
   * шаги - полное обновление, счётчик сбрасывается) и один шаг после сна HAT. Базовый кадр - с маркером в позиции 0. */
  s_mark_x = 8;
  s_mark_y = 20;
  display_set_mode(DISPLAY_MODE_GRAY4);
  draw_pattern();
  draw_marker(s_mark_x, s_mark_y);
  show("partial base 4-gray", false);
  partial_series("4-gray");

  display_set_mode(DISPLAY_MODE_MONO);
  draw_pattern();
  draw_marker(s_mark_x, s_mark_y);
  show("partial base 1-bit", false);
  partial_series("1-bit");

  /* Кадр не менялся, область - весь экран: в 1 bit это частичное обновление окна во весь экран. */
  display_refresh_region(0, 0, PURRGO_DISPLAY_WIDTH, PURRGO_DISPLAY_HEIGHT);
  display_flush();
  purrgo_log("Display test: whole-screen region, same frame %s", purrgo_eink_wait() ? "ok" : "FAILED");
  purrgo_eink_log_stats();
#endif

  display_sleep();
  purrgo_log("Display test: display_sleep (%lu ms)", (unsigned long)(HAL_GetTick() - t0));
  purrgo_hat_log_pins();
#else
  purrgo_log("Display test: frame sent, HAT sleeps after %u ms idle", (unsigned)PURRGO_EINK_SLEEP_AFTER_MS);
#endif
}

#endif /* PURRGO_STAGE9_DISPLAY_TEST */
