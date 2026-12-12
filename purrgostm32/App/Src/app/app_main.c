/*
 * Шаг 9.1.10: главный цикл приложения. См. app_main.h.
 */
#include "app_main.h"

#include "purrgo/app_fsm.h"
#include "purrgo/app_ui.h"
#include "purrgo/boot_banner.h"
#include "purrgo/display_hal.h"
#include "purrgo/gfx_renderer.h"
#include "purrgo/logger.h"

#include "buttons.h"
#include "clock.h"
#include "display_port.h"
#include "eink.h"
#include "log.h"
#include "main.h"

/* Сон приложения не должен быть дольше, чем даёт 16-битный счётчик таймбазы (timebase.h). */
_Static_assert(PURRGO_APP_TICK_MS < 60000U, "PURRGO_APP_TICK_MS is too long for the 16-bit LPTIM1 timebase");

static gfx_context_t s_gfx;
static bool s_ready;   /* дисплей и графика готовы, ядро запущено */

void purrgo_app_main_init(void)
{
  purrgo_display_init();
  if (!purrgo_display_gfx_init(&s_gfx))
  {
    purrgo_log("App: gfx init FAILED, application is not started");
    return;
  }

#if PURRGO_APP_BOOT_BANNER
  /* Первый кадр ядра: баннер (4 gray, полное обновление). Главный цикл ещё не идёт, блокировка безопасна: пока панель
   * обновляется, баннера на экране нет, поэтому ждём конца обновления и держим картинку ещё PURRGO_BOOT_BANNER_MS. Первый
   * кадр приложения - полное обновление (смена экрана в purrgo_app_ui_render()), отдельно "забывать" картинку не нужно. */
  display_set_mode(DISPLAY_MODE_GRAY4);
  purrgo_boot_banner_render(&s_gfx);
  display_refresh();
  if (!purrgo_eink_wait())
  {
    purrgo_log("App: boot banner FAILED");
  }
  HAL_Delay(PURRGO_BOOT_BANNER_MS);
  purrgo_log("App: boot banner %s %s%s", purrgo_boot_version(), purrgo_boot_revision(),
             purrgo_boot_is_debug() ? " (Debug)" : "");
#endif

  purrgo_buttons_init();
  purrgo_app_init();   /* читает PURRGO.CFG с SD (карта включается по требованию) */
  s_ready = true;
  purrgo_log("App: init ok, state %d", (int)purrgo_app_get_state());
}

/* Событие кнопки в конечный автомат ядра. */
static void dispatch_button(purrgo_btn_t ev)
{
  PURRGO_LOGD("Button %s, state %d\r\n", purrgo_buttons_event_name(ev), (int)purrgo_app_get_state());
  purrgo_app_handle_button(ev);
}

/* Нарисовать кадр, если ядро просит и дисплей не читает framebuffer. 80 МГц только на время счёта кадра. */
static void render_if_due(uint32_t now)
{
  if (!purrgo_display_ready_for_render() || !purrgo_app_ui_needs_render(now))
  {
    return;
  }

  const uint32_t t0 = HAL_GetTick();

  (void)purrgo_clock_fast();   /* false - остаёмся на 4 МГц, кадр просто медленнее */
  purrgo_app_ui_render(&s_gfx, purrgo_app_get_gnss_solution(), purrgo_app_get_sun_info());
  purrgo_clock_slow();         /* SPI дисплея и Stop 2 - на 4 МГц */
  PURRGO_LOGD("Frame state %d: %lu ms\r\n", (int)purrgo_app_get_state(), (unsigned long)(HAL_GetTick() - t0));
}

void purrgo_app_main_poll(void)
{
  if (!s_ready)
  {
    return;
  }

  purrgo_app_tick(HAL_GetTick());

  purrgo_buttons_service(purrgo_app_tracker_mode_active());

  purrgo_btn_t ev;

  while (purrgo_buttons_get_event(&ev))
  {
    dispatch_button(ev);
  }

  render_if_due(HAL_GetTick());
}

bool purrgo_app_main_busy(void)
{
  if (!s_ready)
  {
    return false;
  }
  return purrgo_buttons_pending() || (purrgo_display_ready_for_render() && purrgo_app_ui_needs_render(HAL_GetTick()));
}

bool purrgo_app_main_stop2_allowed(void)
{
  return !s_ready || purrgo_app_deep_sleep_allowed(HAL_GetTick());
}

uint32_t purrgo_app_main_next_ms(void)
{
  if (!s_ready)
  {
    return UINT32_MAX;
  }

  uint32_t ms = purrgo_app_deep_sleep_allowed(HAL_GetTick()) ? PURRGO_APP_TICK_MS : PURRGO_APP_BUSY_POLL_MS;
  const uint32_t btn_ms = purrgo_buttons_next_ms(purrgo_app_tracker_mode_active());

  if (btn_ms < ms)
  {
    ms = btn_ms;
  }
  return ms;
}
