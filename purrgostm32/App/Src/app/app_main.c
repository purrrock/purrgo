/*
 * Шаг 9.1.10: главный цикл приложения. См. app_main.h.
 */
#include "app_main.h"

#include "purrgo/app_fsm.h"
#include "purrgo/app_ui.h"
#include "purrgo/boot_banner.h"
#include "purrgo/display_hal.h"
#include "purrgo/gfx_renderer.h"
#include "purrgo/gnss_duty.h"
#include "purrgo/logger.h"
#include "purrgo/map.h"

#include "buttons.h"
#include "clock.h"
#include "display_port.h"
#include "eink.h"
#include "fs_port.h"
#include "fs_stats.h"
#include "gnss_port.h"
#include "power_port.h"
#include "sound_port.h"
#include "loadmon.h"
#include "log.h"
#include "main.h"
#include "stackmon.h"

/* Сон приложения не должен быть дольше, чем даёт 16-битный счётчик таймбазы (timebase.h). */
_Static_assert(PURRGO_APP_TICK_MS < 60000U, "PURRGO_APP_TICK_MS is too long for the 16-bit LPTIM1 timebase");

static gfx_context_t s_gfx;
static bool s_ready;   /* дисплей и графика готовы, ядро запущено */

void purrgo_app_main_init(void)
{
#if PURRGO_FRAME_PROFILE
  purrgo_stack_paint();   /* как можно раньше: глубина стека считается только по закрашенному */
#endif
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
#if PURRGO_APP_GNSS
  purrgo_gnss_init();  /* шаг 9.1.12: модуль и приём включены, настройку отправит purrgo_gnss_io_service() */
#endif
  s_ready = true;
  purrgo_log("App: init ok, state %d", (int)purrgo_app_get_state());
}

/* Событие кнопки в конечный автомат ядра. */
static void dispatch_button(purrgo_btn_t ev)
{
  PURRGO_LOGD("Button %s, state %d\r\n", purrgo_buttons_event_name(ev), (int)purrgo_app_get_state());
  purrgo_app_handle_button(ev);
}

/* Забрать принятое из кольца DMA и отдать ядру, затем настройка приёмника и (Debug) сводка раз в 10 с. */
static void gnss_poll(uint32_t now)
{
  uint8_t byte;

  while (purrgo_gnss_read_byte(&byte))
  {
    purrgo_app_feed_gnss_byte(byte);
  }
  purrgo_gnss_io_service(now);

#if PURRGO_LOG_LEVEL >= PURRGO_LOG_LEVEL_INFO
  static uint32_t s_report_ms;

  if ((purrgo_gnss_io_next_ms(now) != UINT32_MAX) && ((uint32_t)(now - s_report_ms) >= 10000U))
  {
    const purrgo_gnss_solution_t *s = purrgo_app_get_gnss_solution();
    purrgo_gnss_io_stats_t st;

    s_report_ms = now;
    purrgo_gnss_io_stats(&st);
    PURRGO_LOGI("GNSS: valid=%d fix=%u sv=%u time=%d %02u:%02u:%02u UTC, rx %lu B, lost %lu, errors %lu\r\n",
                (int)s->valid, (unsigned)s->fix_type, (unsigned)s->satellites_tracked, (int)s->time_valid,
                (unsigned)s->hours, (unsigned)s->minutes, (unsigned)s->seconds, (unsigned long)st.bytes,
                (unsigned long)st.lost, (unsigned long)st.errors);
  }
#endif
}

/* Нарисовать кадр, если ядро просит и дисплей не читает framebuffer. 80 МГц только на время счёта кадра. */
static void render_if_due(uint32_t now)
{
  /* Шаг 9.1.17: кадр блокирует цикл и меняет частоту шин (тон TIM16 уехал бы), поэтому ждёт конца сигнала. */
  if (purrgo_sound_port_busy() || !purrgo_display_ready_for_render() || !purrgo_app_ui_needs_render(now))
  {
    return;
  }

  const uint32_t t0 = HAL_GetTick();

  purrgo_load_begin(PURRGO_LOAD_RENDER);
#if PURRGO_FRAME_PROFILE
  purrgo_fs_stats_take(NULL);   /* счётчики только этого кадра */
#endif
  (void)purrgo_clock_fast();   /* false - остаёмся на 4 МГц, кадр просто медленнее */
  purrgo_app_ui_render(&s_gfx, purrgo_app_get_gnss_solution(), purrgo_app_get_sun_info());
#if PURRGO_FRAME_PROFILE
  const uint32_t frame_ms = HAL_GetTick() - t0;
  purrgo_fs_stats_t st;

  purrgo_fs_stats_take(&st);
  /* Глубина стека ищется до purrgo_clock_slow(): обход свободной области (десятки КБ) на 80 МГц занимает доли мс. */
  const uint32_t stack_used = purrgo_stack_used();
  const uint32_t stack_free = purrgo_stack_free();
#endif
  const bool was_fast = purrgo_clock_is_fast();   /* false - purrgo_clock_fast() не удалось, кадр шёл на 4 МГц */

  purrgo_clock_slow();         /* SPI дисплея и Stop 2 - на 4 МГц */
  if (was_fast)
  {
    purrgo_load_fast(HAL_GetTick() - t0);   /* -DPURRGO_LOAD_PROFILE=1 (loadmon.h) */
  }
  purrgo_load_end();
#if PURRGO_FRAME_PROFILE
  purrgo_log("Frame: state %d, %lu ms; fs: open %lu (%lu ms), read %lu (%lu B), miss %lu (%lu sect, %lu ms); stack: used %lu B, free %lu B",
             (int)purrgo_app_get_state(), (unsigned long)frame_ms, (unsigned long)st.opens, (unsigned long)st.open_ms,
             (unsigned long)st.reads, (unsigned long)st.read_bytes, (unsigned long)st.misses,
             (unsigned long)st.miss_sectors, (unsigned long)st.miss_ms, (unsigned long)stack_used,
             (unsigned long)stack_free);
#else
  PURRGO_LOGD("Frame state %d: %lu ms\r\n", (int)purrgo_app_get_state(), (unsigned long)(HAL_GetTick() - t0));
#endif
}

void purrgo_app_main_poll(void)
{
  if (!s_ready)
  {
    return;
  }

  const uint32_t now = HAL_GetTick();

  purrgo_load_begin(PURRGO_LOAD_GNSS);
  gnss_poll(now);
  purrgo_load_end();
  purrgo_load_begin(PURRGO_LOAD_APP);
  purrgo_app_tick(now);
  /* Карта SD после мягкой парковки оказалась другой: файлы слоёв закрыты принудительно, указатели ядра недействительны
   * (следующий кадр карты откроет слои заново). */
  if (purrgo_fs_take_card_changed())
  {
    purrgo_map_shutdown();
    purrgo_log("App: SD card changed, map files released");
  }
#if PURRGO_APP_MAP_RELEASE_MS != 0U
  (void)purrgo_map_release_idle(now, PURRGO_APP_MAP_RELEASE_MS);
#endif

  purrgo_buttons_service(purrgo_app_tracker_mode_active());

  purrgo_btn_t ev;

  while (purrgo_buttons_get_event(&ev))
  {
    dispatch_button(ev);
  }
  purrgo_load_end();

  render_if_due(HAL_GetTick());
}

bool purrgo_app_main_busy(void)
{
  if (!s_ready)
  {
    return false;
  }
  return purrgo_buttons_pending() ||
         (!purrgo_sound_port_busy() && purrgo_display_ready_for_render() && purrgo_app_ui_needs_render(HAL_GetTick()));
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
  const uint32_t btn_ms = purrgo_buttons_next_ms();

  if (btn_ms < ms)
  {
    ms = btn_ms;
  }

  const uint32_t now = HAL_GetTick();
  const uint32_t rx_ms = purrgo_gnss_io_next_ms(now);           /* GNSS включён: разбор кольца */
  const uint32_t duty_ms = purrgo_gnss_tracker_wait_ms(now);    /* GNSS в паузе между окнами: срок включения */

  if (rx_ms < ms)
  {
    ms = rx_ms;
  }
  if (duty_ms < ms)
  {
    ms = duty_ms;
  }

  const uint32_t power_ms = purrgo_power_port_next_ms();   /* шаг 9.1.16: подтверждение просадки VDD */

  if (power_ms < ms)
  {
    ms = power_ms;
  }
  return ms;
}
