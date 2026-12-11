/*
 * Шаг 9.1.9: кнопки в главном цикле. См. button_app.h.
 */
#include "button_app.h"

#include "buttons.h"
#include "log.h"
#include "main.h"

#if PURRGO_STAGE9_BUTTON_TEST == 2
#include "purrgo/app_fsm.h"
#include "purrgo/app_ui.h"
#include "purrgo/gfx_renderer.h"

#include "clock.h"
#include "display_port.h"
#endif

#if PURRGO_STAGE9_BUTTON_TEST == 2
/* Пока ядру не нужна перерисовка, будить МК не реже раза в секунду (отложенный после неудачи кадр, шаг 9.1.10 заменит). */
#define BUTTON_APP_WAKE_MS 1000U

static gfx_context_t s_gfx;
static bool s_gfx_ok;
#endif

static bool combo_enabled(void)
{
#if PURRGO_STAGE9_BUTTON_TEST == 2
  return purrgo_app_tracker_mode_active();
#elif PURRGO_STAGE9_BUTTON_TEST == 1
  return true;
#else
  return false;
#endif
}

void purrgo_button_app_init(void)
{
  purrgo_buttons_init();
  purrgo_log("Buttons: init, test mode %d", PURRGO_STAGE9_BUTTON_TEST);
#if PURRGO_STAGE9_BUTTON_TEST == 2
  purrgo_display_init();
  s_gfx_ok = purrgo_display_gfx_init(&s_gfx);
  purrgo_log("Buttons: gfx %s", s_gfx_ok ? "ok" : "FAILED");
  purrgo_app_init();
  purrgo_log("Buttons: app init, state %d", (int)purrgo_app_get_state());
#endif
}

#if PURRGO_STAGE9_BUTTON_TEST == 2
static bool render_due(uint32_t now)
{
  return s_gfx_ok && purrgo_display_ready_for_render() && purrgo_app_ui_needs_render(now);
}
#endif

void purrgo_button_app_poll(void)
{
  purrgo_btn_t ev;

  purrgo_buttons_service(combo_enabled());
  while (purrgo_buttons_get_event(&ev))
  {
#if PURRGO_STAGE9_BUTTON_TEST == 2
    const purrgo_state_t before = purrgo_app_get_state();

    purrgo_app_handle_button(ev);
    purrgo_log("BTN: %s, state %d -> %d", purrgo_buttons_event_name(ev), (int)before, (int)purrgo_app_get_state());
#else
    purrgo_log("BTN: %s", purrgo_buttons_event_name(ev));
#endif
  }

#if PURRGO_STAGE9_BUTTON_TEST == 2
  const uint32_t now = HAL_GetTick();

  if (render_due(now))
  {
    const uint32_t t0 = HAL_GetTick();

    (void)purrgo_clock_fast();
    purrgo_app_ui_render(&s_gfx, purrgo_app_get_gnss_solution(), purrgo_app_get_sun_info());
    purrgo_clock_slow();
    purrgo_display_poll();   /* сразу запустить поставленное обновление */
    purrgo_log("BTN: frame drawn, state %d (%lu ms)", (int)purrgo_app_get_state(), (unsigned long)(HAL_GetTick() - t0));
  }
#endif
}

bool purrgo_button_app_busy(void)
{
  if (purrgo_buttons_pending())
  {
    return true;
  }
#if PURRGO_STAGE9_BUTTON_TEST == 2
  return render_due(HAL_GetTick());
#else
  return false;
#endif
}

uint32_t purrgo_button_app_next_ms(void)
{
  uint32_t ms = purrgo_buttons_next_ms(combo_enabled());

#if PURRGO_STAGE9_BUTTON_TEST == 2
  if (ms > BUTTON_APP_WAKE_MS)
  {
    ms = BUTTON_APP_WAKE_MS;
  }
#endif
  return ms;
}
