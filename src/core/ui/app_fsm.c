#include <stdio.h>

#include "purrgo/ui/ui_dirty.h"
#include "purrgo/app_fsm.h"
#include "purrgo/map_controller.h"
#include "purrgo/config.h"
#include "purrgo/system_time.h"
#include "purrgo/gnss_ubx.h"
#include "purrgo/gnss_io.h"
#include "purrgo/gnss_duty.h"
#include "purrgo/sun.h"
#include "purrgo/trip_computer.h"
#include "purrgo/menu_controller.h"
#include "purrgo/track_logger.h"
#include "purrgo/supply.h"
#include "purrgo/logger.h"
#include "purrgo/hardware_config.h"
#include "purrgo/book_reader.h"
#include "purrgo/battery.h"
#include "purrgo/waypoint.h"
#include "purrgo/map_search.h"
#include "purrgo/poi_search.h"
#include "purrgo/search_screen.h"
#include "purrgo/sound.h"
#include "purrgo/hw_fault.h"
#include "purrgo/hw_health.h"
#include "purrgo/map.h"
#include "purrgo/power.h"
#include "gnss/gnss_feed.h"
#include "purrgo/utc_hint.h"
#include "nav/logger_retry.h"
#include "ui/app_data_change.h"
#include "ui/app_keymap.h"

/*
 * Политика перерисовки по данным (GNSS, заряд батареи) - purrgo/ui/ui_dirty.h:
 * нажатия кнопок и смена валидности фикса перерисовывают экран сразу, остальные
 * изменения копятся и выводятся не чаще PURRGO_UI_MIN_DATA_REDRAW_MS (на карте PURRGO_UI_MIN_MAP_REDRAW_MS). Пороги, при
 * которых изменение данных считается заметным, и показанные на экране значения -
 * в ui/app_data_change.h.
 */

// Текущее состояние конечного автомата
static purrgo_state_t current_state;
static purrgo_gnss_solution_t prev_fix = {0};

// Живое состояние приёмника: разбор потока, текущее решение, таймаут фикса (gnss/gnss_feed.h)
static purrgo_gnss_feed_t gnss_feed;
static purrgo_sun_info_t internal_sun_info = {0};
static bool first_fix_obtained = false;
/* Отсчёт до заката/восхода посчитан по действующему времени и позиции (иначе time_to_event_min = -1). */
static bool sun_countdown_known = false;
static uint32_t last_sun_update_ms = 0;
static uint32_t last_gnss_update_ms = 0;
/* Последняя позиция действующего фикса (purrgo_app_get_last_position()). */
static bool last_pos_known = false;
static int32_t last_pos_lat_1e7 = 0;
static int32_t last_pos_lon_1e7 = 0;
/* Время (UTC) последнего действующего фикса с достоверной датой (purrgo_app_get_last_fix_time()). */
static bool last_fix_time_known = false;
static purrgo_gnss_solution_t last_fix_time;

/* Диагностические строки приёмника в логе в трекере: раз в минуту (на карте - раз в 5 с). */
#define TRACKER_DIAG_LOG_INTERVAL_MS 60000U

/* Номер решения приёмника (gnss_feed.fix_seq), уже переданного логгеру в трекере. */
static uint32_t tracker_logged_seq = 0;

// Политика перерисовки
static bool render_gate_active = false;
static uint32_t render_not_before_ms = 0;
static purrgo_app_data_change_t data_change = {0};

// Политика повторных попыток логгера (nav/logger_retry.h)
static purrgo_logger_retry_t logger_retry = {0};

/*
 * Нужен ли кадр с предупреждением о сбое (режим трекера при неисправном дисплее, полный останов): один
 * кадр, дальше перерисовок нет (purrgo_app_ui_fault_frame_done()).
 */
static bool s_fault_frame_pending = false;

static bool is_book_state(purrgo_state_t state) {
    return state == APP_STATE_BOOK_LIST || state == APP_STATE_BOOK_READ ||
           state == APP_STATE_BOOK_SEARCH_INPUT;
}

// Экраны, на которых в строке статуса выводится заряд батареи.
static bool state_shows_battery(purrgo_state_t state) {
    return state == APP_STATE_MAP || state == APP_STATE_BOOK_READ;
}

// Экраны с постоянным индикатором блокировки записи из-за низкого питания (purrgo/supply.h).
static bool state_shows_supply_indicator(purrgo_state_t state) {
    return state == APP_STATE_MAP || state == APP_STATE_TRIP_COMPUTER;
}

/*
 * Общий итог обработки кнопки для всех режимов: перерисовка нужна, если
 * контроллер принял кнопку (changed) или экран сменился; возврат на карту -
 * ещё и полная перерисовка карты.
 */
static void ui_input_done(purrgo_state_t prev_state, bool changed) {
    if (!changed && current_state == prev_state) {
        return;
    }
    purrgo_ui_dirty_mark(UI_DIRTY_SCREEN);
    if (current_state == APP_STATE_MAP && prev_state != APP_STATE_MAP) {
        purrgo_ui_dirty_mark(UI_DIRTY_MAP);
    }
}

/*
 * Вход в режим чтения: читалка уже остановила трек и GNSS. Здесь сбрасывается
 * состояние навигатора: фикса нет, накопленная перерисовка по данным не нужна.
 */
static void book_mode_entered(void) {
    purrgo_gnss_feed_invalidate(&gnss_feed);
    prev_fix = gnss_feed.solution;
    purrgo_app_data_change_forget_marker(&data_change);
    purrgo_app_data_change_forget_pos(&data_change);
    purrgo_ui_dirty_defer_cancel();
}

/*
 * Выход из режима чтения: GNSS уже включён читалкой. Приёмнику нужно время на
 * фикс, поэтому таймаут молчания отсчитывается заново, а карта перерисуется
 * при возврате на неё.
 */
static void book_mode_left(void) {
    const uint32_t now = purrgo_system_time_ms();
    purrgo_gnss_feed_restart(&gnss_feed, now);
    last_gnss_update_ms = now;
    purrgo_ui_dirty_defer_cancel();
    purrgo_ui_dirty_mark(UI_DIRTY_MAP);
}

/*
 * Вход в режим трекера с отключённым дисплеем: запись трека идёт как в режиме
 * EXPEDITION независимо от настройки LOG. Настройка в app_config не меняется:
 * по выходу логгеру возвращается выбранный пользователем режим. Экран сразу
 * перерисовывается в экран трекера (purrgo_app_ui_render), дальше обновляется
 * раз в PURRGO_UI_TRACKER_REDRAW_MS: итоги записи и сбои (tracker_status.h).
 */
#if PURRGO_GNSS_TRACKER_ACTIVE
/* Что политика цикла по EN (purrgo/gnss_duty.h) знает о текущем решении приёмника. */
static purrgo_gnss_duty_input_t tracker_duty_input(void) {
    purrgo_gnss_duty_input_t in;

    in.fix_seq = gnss_feed.fix_seq;
    in.valid = gnss_feed.solution.valid;
    in.time_valid = gnss_feed.solution.time_valid;
    in.fix_type = gnss_feed.solution.fix_type;
    in.acc_valid = gnss_feed.solution.acc_valid;
    in.hacc_mm = gnss_feed.solution.acc_valid ? gnss_feed.solution.hacc_mm : 0U;
    in.bbr_lost = false;   /* приходит через purrgo_gnss_tracker_note_config_lost() */
    /*
     * Скорость для периода и порога точности: только из решения с gnssFixOK (без него ядро обнуляет speed_knots).
     * Сотые доли узла -> мм/с: x * 1852 / 360 (обратно к gnss_ubx.c).
     */
    in.speed_valid = gnss_feed.solution.valid;
    in.speed_mm_s = (in.speed_valid && (gnss_feed.solution.speed_knots > 0))
                        ? (uint32_t)(((int64_t)gnss_feed.solution.speed_knots * 1852) / 360)
                        : 0U;
#if PURRGO_GNSS_UBX
    /*
     * Без gnssFixOK ядро не даёт ни типа фикса, ни точности, а автомату они нужны, чтобы закончить окно по "лучшему
     * доступному" решению. Время - по validTime: его достаточно, чтобы старт считался горячим.
     */
    const purrgo_gnss_ubx_status_t *st = purrgo_gnss_ubx_status();

    if (st->pvt_valid) {
        in.time_valid = in.time_valid || st->pvt_time_valid;
        if (!st->pvt_fix_ok && (st->pvt_fix_type >= 2U) && (st->pvt_fix_type <= 3U)) {
            in.fix_type = st->pvt_fix_type;
            in.acc_valid = (st->pvt_hacc_mm != UINT32_MAX);
            in.hacc_mm = st->pvt_hacc_mm;
        }
    }
#endif
    return in;
}
#endif

/*
 * Засып приёмника в навигации. Карта, путевой компьютер и меню без фикса держат приёмник в поиске на полной
 * мощности (~25 мА против 11-18 мА с фиксом): в помещении или на стоянке без неба батарея уходит впустую. Если фикса
 * нет дольше PURRGO_GNSS_NAP_AFTER_S, приёмник переводится на тот же цикл по EN, что и в трекере (окна поиска и
 * паузы - gnss_duty.h), режим экрана не меняется. Запись трека засыпанию не мешает: дыры в треке лучше разряженной
 * батареи. Выход: любая кнопка (непрерывная навигация, отсчёт начинается заново) или принятый фикс.
 */
#if PURRGO_GNSS_TRACKER_ACTIVE && (PURRGO_GNSS_NAP_AFTER_S > 0)
#define GNSS_NAP 1
static bool s_nap_active;
static uint32_t s_nofix_since_ms;   /* с этого момента фикса нет (пока отсчёт идёт) */
/* Был ли фикс при нынешнем непрерывном приёме и когда в последний раз. */
static bool s_nap_had_fix;
static uint32_t s_nap_fix_ms;

/* Состояния, в которых приёмник нужен непрерывно и может засыпать: не читалка (GNSS выключен), не трекер, не останов. */
static bool nap_state_eligible(void) {
    return !is_book_state(current_state) && current_state != APP_STATE_TRACKER_SCREEN_OFF &&
           current_state != APP_STATE_FAULT_HALT && !purrgo_hw_dead(PURRGO_HWF_GNSS);
}

/* Подпись GNSS в строке статуса и на путевом компьютере меняется: перерисовать только то, что её показывает. */
static void nap_ui_refresh(void) {
    if (current_state == APP_STATE_TRIP_COMPUTER) {
        purrgo_ui_dirty_mark(UI_DIRTY_SCREEN);
    } else if (current_state == APP_STATE_MAP) {
        purrgo_ui_dirty_mark(UI_DIRTY_STATUS);
    }
    purrgo_ui_dirty_defer();
}

static void nap_note_fix(uint32_t now_ms) {
    s_nap_had_fix = true;
    s_nap_fix_ms = now_ms;
}

/* Фикс был недавно: эфемериды у приёмника свежие, засыпать можно раньше и окнами горячего старта. */
static bool nap_fix_recent(uint32_t now_ms) {
    return s_nap_had_fix && (uint32_t)(now_ms - s_nap_fix_ms) < ((uint32_t)PURRGO_GNSS_DUTY_COLD_AGE_S * 1000U);
}

/* Сколько без фикса держать приёмник в непрерывном поиске. */
static uint32_t nap_after_ms(uint32_t now_ms) {
    uint32_t after_s = (uint32_t)PURRGO_GNSS_NAP_AFTER_S;

#if PURRGO_GNSS_NAP_LOST_S > 0
    if (nap_fix_recent(now_ms) && (uint32_t)PURRGO_GNSS_NAP_LOST_S < after_s) {
        after_s = (uint32_t)PURRGO_GNSS_NAP_LOST_S;
    }
#else
    (void)now_ms;
#endif
    return after_s * 1000U;
}

static void nap_begin(uint32_t now_ms) {
    const purrgo_gnss_duty_input_t in = tracker_duty_input();
    const bool recent = nap_fix_recent(now_ms);

    PURRGO_LOG("GNSS nap: no fix for %lu s, EN cycle, %s start (any button wakes the receiver)\r\n",
               (unsigned long)((uint32_t)(now_ms - s_nofix_since_ms) / 1000U), recent ? "hot" : "cold");
    s_nap_active = true;
    /* "Лучшее доступное" решение засып не заканчивает: в помещении оно приходит по 3 слабым спутникам (9.1.18). */
    purrgo_gnss_tracker_start_ex(now_ms, &in, recent, false);
    purrgo_gnss_feed_restart_silence(&gnss_feed, now_ms);
    nap_ui_refresh();
}

/* Вернуть непрерывную навигацию (PSMCT, полный набор сообщений). */
static void nap_end(uint32_t now_ms, const char *why) {
    if (!s_nap_active) {
        return;
    }
    PURRGO_LOG("GNSS nap: over (%s)\r\n", why);
    s_nap_active = false;
    purrgo_gnss_tracker_stop();
    purrgo_gnss_feed_restart(&gnss_feed, now_ms);
    last_gnss_update_ms = now_ms;
    s_nofix_since_ms = now_ms;
    nap_ui_refresh();
}

static void nap_service(uint32_t now_ms) {
    if (s_nap_active) {
        if (!nap_state_eligible()) {
            nap_end(now_ms, "mode changed");
            return;
        }
        const purrgo_gnss_duty_input_t in = tracker_duty_input();

        purrgo_gnss_tracker_tick(now_ms, &in);   /* включение, приём фикса, выключение, паузы */
        if (purrgo_gnss_tracker_fix_accepted()) {
            nap_note_fix(now_ms);   /* засып принимает только настоящий фикс (gnssFixOK), см. nap_begin */
            nap_end(now_ms, "fix");
        }
        return;
    }
    if (!nap_state_eligible()) {
        /* Читалка (GNSS выключен), трекер, отказ: непрерывный приём прервался, что знает приёмник - неизвестно. */
        s_nap_had_fix = false;
        s_nofix_since_ms = now_ms;
        return;
    }
    if (gnss_feed.solution.valid) {
        nap_note_fix(now_ms);
        s_nofix_since_ms = now_ms;   /* отсчёт идёт только пока фикса нет */
        return;
    }
    if ((uint32_t)(now_ms - s_nofix_since_ms) >= nap_after_ms(now_ms)) {
        nap_begin(now_ms);
    }
}
#endif /* PURRGO_GNSS_TRACKER_ACTIVE && PURRGO_GNSS_NAP_AFTER_S > 0 */

/* Что трекер делает с приёмником, для строки лога. */
#if PURRGO_GNSS_TRACKER_ACTIVE
#define TRACKER_LOG_GNSS "EN cycle"
#else
#define TRACKER_LOG_GNSS "receiver untouched"
#endif

/* Между записями файл трека закрывается и SD отключается сразу (purrgo_logger_set_release_between_writes). */
#define TRACKER_SD_RELEASE \
    ((PURRGO_TRACKER_SD_RELEASE_MIN_PERIOD_S > 0) && (PURRGO_GNSS_TRACKER_PERIOD_S >= PURRGO_TRACKER_SD_RELEASE_MIN_PERIOD_S))

static void tracker_mode_entered(void) {
    PURRGO_LOG("Tracker mode: entered (%s, period %u s, SD %s between writes)\r\n", TRACKER_LOG_GNSS,
               (unsigned)PURRGO_GNSS_TRACKER_PERIOD_S, TRACKER_SD_RELEASE ? "parked" : "kept on");
    purrgo_logger_set_mode(LOGGER_MODE_EXPEDITION);
    purrgo_logger_set_release_between_writes(TRACKER_SD_RELEASE);
    render_gate_active = false;
    purrgo_ui_dirty_defer_cancel();
    purrgo_ui_dirty_now(purrgo_system_time_ms());   /* первый кадр сразу, следующий - через период трекера */
    tracker_logged_seq = gnss_feed.fix_seq - 1U;   /* действующий фикс уходит логгеру один раз сразу */

    /*
     * Экрану и трекеру не нужен фикс каждую секунду. Цикл по EN: прошивка сама включает приёмник раз в период,
     * ждёт фикс и выключает (purrgo_gnss_tracker_*).
     * Таймаут фикса длиннее на всё время режима (gnss_fix_timeout_ms); отсчёт молчания начинается
     * заново, чтобы последняя секунда до входа не считалась.
     */
#ifdef GNSS_NAP
    s_nap_active = false;   /* вход в трекер без кнопки (отказ дисплея): автомат ниже перезапускается, засып закончен */
#endif
#if PURRGO_GNSS_TRACKER_ACTIVE
    {
        const purrgo_gnss_duty_input_t in = tracker_duty_input();

        /* Решение, действовавшее при входе, делает первый старт горячим (эфемериды у приёмника есть). */
        purrgo_gnss_tracker_start(purrgo_system_time_ms(), &in, gnss_feed.solution.valid);
    }
#endif
    purrgo_gnss_feed_restart_silence(&gnss_feed, purrgo_system_time_ms());
#if PURRGO_GNSS_UBX
    purrgo_gnss_ubx_set_log_interval_ms(TRACKER_DIAG_LOG_INTERVAL_MS);   /* реже, чем на карте */
#endif
}

/*
 * Выход из режима трекера: логгеру возвращается режим из настроек (при OFF
 * запись останавливается), приёмник работал всё время, поэтому таймаут фикса
 * отсчитывается заново, а карта перерисуется полностью.
 */
static void tracker_mode_left(void) {
    const uint32_t now = purrgo_system_time_ms();

    PURRGO_LOG("Tracker mode: left\r\n");
    purrgo_logger_set_release_between_writes(PURRGO_TRACK_SD_RELEASE_ALWAYS != 0);

    /*
     * Приёмник возвращается к данным каждую секунду: он перезапускается с профилем навигации
     * (полный набор сообщений).
     */
#if PURRGO_GNSS_TRACKER_ACTIVE
    purrgo_gnss_tracker_stop();
#endif
#if PURRGO_GNSS_UBX
    purrgo_gnss_ubx_set_log_interval_ms(0U);
#endif

    purrgo_logger_set_mode(app_config.log_mode);
    purrgo_gnss_feed_restart(&gnss_feed, now);
    last_gnss_update_ms = now;
    purrgo_app_data_change_forget_marker(&data_change);
    purrgo_app_data_change_forget_pos(&data_change);
    purrgo_ui_dirty_defer_cancel();
    purrgo_ui_dirty_mark(UI_DIRTY_MAP);
    purrgo_ui_dirty_mark(UI_DIRTY_STATUS);
}

bool purrgo_app_tracker_mode_active(void) {
    return current_state == APP_STATE_TRACKER_SCREEN_OFF;
}

bool purrgo_app_gnss_napping(void) {
#ifdef GNSS_NAP
    return s_nap_active;
#else
    return false;
#endif
}

bool purrgo_app_gnss_gaps_expected(void) {
    return purrgo_app_tracker_mode_active() || purrgo_app_gnss_napping();
}

/*
 * Приложение в покое: платформа может остановить МК (Stop 2) до кнопки, данных от приёмника или
 * ближайшего периодического тика (платформа будит МК не реже раза в несколько секунд).
 *
 * Читалка: ждать нечего, кроме кнопок и редких тиков (сохранение позиции, заряд батареи, питание).
 * Карта, путевой компьютер, меню, трекер: всё, что зависит от времени (1-секундный такт, отложенная
 * перерисовка по данным, таймауты фикса и логгера), продвигается по приходу данных GNSS и по
 * периодическому пробуждению; перерисовки по таймеру короче этого периода в ядре нет, кроме паузы
 * после неудачного рендера (render_gate_active) - на её время спать нельзя.
 *
 * Условия платформы (дисплей, кнопки, вход GNSS) проверяет она сама.
 */
bool purrgo_app_deep_sleep_allowed(uint32_t now_ms) {
    if (purrgo_book_reader_search_running() || purrgo_poi_search_running() || purrgo_search_screen_busy()) {
        return false;
    }
    if (render_gate_active) {
        return false;
    }
    return !purrgo_app_ui_needs_render(now_ms);
}

#if PURRGO_GNSS_UBX
/*
 * Начат новый трек (новый GPX-файл): дистанция трека отсчитывается заново - сброс
 * одометра модуля (UBX-NAV-RESETODO). Вызывается логгером из track_logger_service().
 */
static void on_new_track(void) {
    purrgo_gnss_ubx_reset_trip(purrgo_system_time_ms());
}
#endif

void purrgo_app_init(void) {
    purrgo_logger_retry_reset(&logger_retry);
    purrgo_gnss_feed_init(&gnss_feed, purrgo_system_time_ms());
#if PURRGO_GNSS_UBX
    purrgo_gnss_ubx_init();
    purrgo_logger_set_new_track_callback(on_new_track);
#endif
    first_fix_obtained = false;
    sun_countdown_known = false;
#ifdef GNSS_NAP
    s_nap_active = false;
    s_nofix_since_ms = purrgo_system_time_ms();
    s_nap_had_fix = false;
#endif
    last_pos_known = false;
    last_fix_time_known = false;
    purrgo_poi_search_cancel();
    purrgo_map_search_close();
    last_sun_update_ms = 0;
    last_gnss_update_ms = purrgo_system_time_ms();
    purrgo_ui_dirty_throttle_reset(last_gnss_update_ms);
    purrgo_battery_monitor_reset();
    purrgo_supply_reset();
    purrgo_hw_health_reset(last_gnss_update_ms);
    s_fault_frame_pending = false;
    render_gate_active = false;
    purrgo_app_data_change_reset(&data_change);
    /*
     * First try to load the persistent configuration.
     * purrgo_config_load() initializes default values and creates
     * PURRGO.CFG when the file does not exist.
     *
     * Therefore the application should NOT call purrgo_config_init()
     * unconditionally here: doing so would overwrite the values
     * loaded from PURRGO.CFG.
     */
    /* Время сеанса прежнего запуска не переносим; "пол" (LAST_UTC) загрузит purrgo_config_load(). */
    purrgo_utc_hint_reset();
    purrgo_config_load();

    /* Запись лога на SD, если включена в настройках (сам файл откроется, когда карта будет готова). */
    purrgo_logger_sd_set_enabled(app_config.sd_log);

    purrgo_logger_set_release_between_writes(PURRGO_TRACK_SD_RELEASE_ALWAYS != 0);

    purrgo_map_controller_init();
    purrgo_menu_controller_init();
    purrgo_trip_computer_init();

    current_state = APP_STATE_MAP;
}

purrgo_state_t purrgo_app_get_state(void) {
    return current_state;
}

void purrgo_app_ui_defer_render(uint32_t delay_ms) {
    render_not_before_ms = purrgo_system_time_ms() + delay_ms;
    render_gate_active = true;
}

void purrgo_app_ui_fault_frame_done(void) {
    s_fault_frame_pending = false;
}

bool purrgo_app_ui_needs_render(uint32_t now_ms) {
    /*
     * Неисправный дисплей и полный останов: нужен один кадр с предупреждением, дальше экран не
     * трогаем (иначе дисплей, который не отвечает, держал бы прибор от глубокого сна).
     */
    if ((current_state == APP_STATE_FAULT_HALT || purrgo_hw_dead(PURRGO_HWF_DISPLAY)) && !s_fault_frame_pending) {
        return false;
    }
    /*
     * Флаг карты имеет смысл только на экране карты: на остальных экранах
     * он остаётся взведённым до возврата и не должен гнать перерисовку.
     */
    bool map_needs = (current_state == APP_STATE_MAP) && purrgo_ui_dirty_test(UI_DIRTY_MAP);

    if (!purrgo_ui_dirty_test(UI_DIRTY_SCREEN) && !map_needs) {
        return false;
    }

    if (render_gate_active) {
        if ((int32_t)(now_ms - render_not_before_ms) < 0) {
            return false;
        }
        render_gate_active = false;
    }
    return true;
}

/*
 * Какой таблицей кнопок пользуется экран. false - у экрана нет раскладки "кнопка ->
 * действие" (читалка и трекер разбирают кнопки сами и сюда не доходят).
 */
static bool state_keymap_screen(purrgo_state_t state, app_keymap_screen_t* screen) {
    if (state == APP_STATE_MAP) {
        *screen = APP_KEYMAP_MAP;
    } else if (state == APP_STATE_TRIP_COMPUTER) {
        *screen = APP_KEYMAP_TRIP;
    } else if (state == APP_STATE_MENU_POI_RESULTS) {
        *screen = APP_KEYMAP_MENU_OK_LONG;   /* короткое K3 - на карту, долгое - сделать целью */
    } else if (purrgo_menu_controller_owns_state(state)) {
        *screen = APP_KEYMAP_MENU;
    } else {
        return false;
    }
    return true;
}

/*
 * Читалка: кнопки (короткие и длинные) разбирает сама читалка, а не общая
 * схема "кнопка -> действие". Выход из читалки - в главное меню.
 */
static void handle_book_button(purrgo_btn_t button, purrgo_state_t prev_state) {
    purrgo_state_t next_state = current_state;

    render_gate_active = false;
    const bool redraw = purrgo_book_reader_handle_button(current_state, button, &next_state);
    current_state = next_state;
    if (!is_book_state(current_state)) {
        book_mode_left();
        purrgo_menu_controller_on_enter(APP_STATE_MENU_MAIN);
    }
    ui_input_done(prev_state, redraw);
}

/*
 * Умный поиск: кнопки (короткие и длинные) разбирает экран поиска, а не общая схема
 * "кнопка -> действие". Выход - в главное меню, показ объекта - на карту.
 */
static void handle_search_button(purrgo_btn_t button, purrgo_state_t prev_state) {
    purrgo_state_t next_state = current_state;

    render_gate_active = false;
    const bool redraw = purrgo_search_screen_handle_button(button, &next_state);
    current_state = next_state;
    if (current_state == APP_STATE_MENU_MAIN) {
        purrgo_menu_controller_on_enter(APP_STATE_MENU_MAIN);
    }
    ui_input_done(prev_state, redraw);
}

/*
 * Действие передаётся контроллеру экрана. true - контроллер принял кнопку (состояние
 * экрана могло измениться). Меню может сменить состояние: вход в читалку или трекер
 * подготавливает режим.
 */
static bool dispatch_action(purrgo_action_t action) {
    if (purrgo_menu_controller_owns_state(current_state)) {
        purrgo_state_t next_state = current_state;
        const bool handled = purrgo_menu_controller_handle_button(current_state, action, &next_state);

        current_state = next_state;
        if (is_book_state(current_state)) {
            book_mode_entered();   // пункт BOOKS: читалка уже выключила GNSS и трек
        } else if (current_state == APP_STATE_TRACKER_SCREEN_OFF) {
            tracker_mode_entered();   // пункт меню TRACKER: трек как EXPEDITION, экран отключается
        }
        return handled;
    }
    if (current_state == APP_STATE_MAP) {
        return purrgo_map_controller_handle_button(action);
    }
    if (current_state == APP_STATE_TRIP_COMPUTER) {
        return purrgo_trip_computer_handle_button(action);
    }
    return false;
}

// Циклическое переключение основных экранов (Garmin eTrex Page Loop): карта -> путевой компьютер -> меню.
static void page_loop_next(void) {
    switch (current_state) {
        case APP_STATE_MAP:
            current_state = APP_STATE_TRIP_COMPUTER;
            break;

        case APP_STATE_TRIP_COMPUTER:
            current_state = APP_STATE_MENU_MAIN;
            purrgo_menu_controller_on_enter(APP_STATE_MENU_MAIN);
            break;

        default:
            current_state = APP_STATE_MAP;
            purrgo_ui_dirty_mark(UI_DIRTY_MAP);
            break;
    }
}

void purrgo_app_handle_button(purrgo_btn_t button) {
    const purrgo_state_t prev_state = current_state;

    /* Полный останов: кнопки не действуют (выход только по выключателю батарей или пробе SD и GNSS). */
    if (current_state == APP_STATE_FAULT_HALT) {
        return;
    }

#ifdef GNSS_NAP
    /* Любая кнопка будит приёмник: непрерывная навигация, дальше кнопка обрабатывается как обычно. */
    nap_end(purrgo_system_time_ms(), "button");
#endif

    /*
     * Трекер с отключённым дисплеем: единственное действие - выход по
     * одновременному нажатию K1 и K4. Остальные кнопки (случайные нажатия в
     * кармане) игнорируются и экран не перерисовывают.
     */
    if (current_state == APP_STATE_TRACKER_SCREEN_OFF) {
        if (button == PURRGO_BTN_COMBO_K1_K4) {
            /* Дисплей неисправен: на карту вернуться некуда, K1 + K4 выключает прибор. */
            if (purrgo_hw_dead(PURRGO_HWF_DISPLAY)) {
                purrgo_system_power_off();
                return;
            }
            current_state = APP_STATE_MAP;
            tracker_mode_left();
            ui_input_done(prev_state, true);
        }
        return;
    }

    /* Комбинация K1+K4 имеет смысл только в режиме трекера. */
    if (button == PURRGO_BTN_COMBO_K1_K4) {
        return;
    }

    /*
     * Тихий щелчок на каждое принятое событие кнопки: E-Ink обновляется секунды, и звук
     * подтверждает, что нажатие дошло до прибора (purrgo/sound.h; при SOUND = OFF - тишина).
     */
    purrgo_sound_play(PURRGO_SOUND_CLICK);

    if (current_state == APP_STATE_SEARCH) {
        handle_search_button(button, prev_state);
        return;
    }

    if (is_book_state(current_state)) {
        handle_book_button(button, prev_state);
        return;
    }

    // Кнопка -> действие по таблице текущего экрана (ui/app_keymap.c)
    purrgo_action_t action = PURRGO_ACTION_NONE;
    app_keymap_screen_t keymap_screen;

    if (state_keymap_screen(current_state, &keymap_screen)) {
        action = purrgo_app_keymap_action(keymap_screen, button);
    }

    // Нераспознанная кнопка ничего не делает и не вызывает перерисовку.
    if (action == PURRGO_ACTION_NONE) {
        return;
    }

    // Реакция на пользователя не ждёт интервала между обновлениями данных.
    render_gate_active = false;

    if (dispatch_action(action)) {
        // Контроллер принял кнопку: состояние экрана могло измениться.
        ui_input_done(prev_state, true);
        return;
    }

    // Контроллер кнопку не принял: "меню" листает основные экраны.
    if (action == PURRGO_ACTION_MENU) {
        page_loop_next();
    }

    // Переход между экранами всегда требует перерисовки.
    ui_input_done(prev_state, false);
}

void purrgo_app_notify_marker_rendered(const purrgo_gnss_solution_t* rendered_fix) {
    purrgo_app_data_change_marker_rendered(&data_change, rendered_fix);
}

const purrgo_gnss_solution_t* purrgo_app_get_gnss_solution(void) {
    return &gnss_feed.solution;
}

bool purrgo_app_get_last_fix_time(purrgo_gnss_solution_t* utc) {
    if (!last_fix_time_known || utc == NULL) {
        return false;
    }
    *utc = last_fix_time;
    return true;
}

bool purrgo_app_get_last_position(int32_t* lat_1e7, int32_t* lon_1e7) {
    if (!last_pos_known || lat_1e7 == NULL || lon_1e7 == NULL) {
        return false;
    }
    *lat_1e7 = last_pos_lat_1e7;
    *lon_1e7 = last_pos_lon_1e7;
    return true;
}

const purrgo_sun_info_t* purrgo_app_get_sun_info(void) {
    return first_fix_obtained ? &internal_sun_info : NULL;
}

void purrgo_app_feed_gnss_byte(uint8_t byte) {
    purrgo_gnss_feed_byte(&gnss_feed, byte);
}

/*
 * Срок, после которого молчание приёмника считается потерей фикса. В трекере приёмник включается раз в
 * PURRGO_GNSS_TRACKER_PERIOD_S и выключен между точками, поэтому срок там длиннее и задаётся политикой цикла по EN.
 */
static uint32_t gnss_fix_timeout_ms(void) {
#if PURRGO_GNSS_TRACKER_ACTIVE
    if (current_state == APP_STATE_TRACKER_SCREEN_OFF || purrgo_app_gnss_napping()) {
        return purrgo_gnss_tracker_fix_timeout_ms();   /* растёт вместе с паузами при промахах */
    }
#endif
    return PURRGO_GNSS_FIX_TIMEOUT_MS;
}

/*
 * Восход/закат: считаются по первому фиксу и затем раз в минуту. Первый фикс после
 * включения - ещё и сигнал (PURRGO_SOUND_FIX_BEEP).
 */
static void sun_service(uint32_t now_ms) {
    /*
     * Отсчёт "до заката/восхода" считается от текущего времени и позиции. Если время или
     * позиция неизвестны, отсчёт не обновляется и стал бы ложным: он объявляется неизвестным
     * (UI рисует прочерки), а время восхода/заката и длина дня остаются прежними.
     */
    if (!gnss_feed.solution.valid || !gnss_feed.solution.time_valid) {
        if (sun_countdown_known) {
            sun_countdown_known = false;
            internal_sun_info.time_to_event_min = -1;
        }
        return;
    }
    if (first_fix_obtained && sun_countdown_known && (now_ms - last_sun_update_ms < 60000U)) {
        return;
    }

    purrgo_sun_calc(
        gnss_feed.solution.lat_1e7,
        gnss_feed.solution.lon_1e7,
        gnss_feed.solution.year % 100U,
        gnss_feed.solution.month,
        gnss_feed.solution.day,
        gnss_feed.solution.hours,
        gnss_feed.solution.minutes,
        app_config.tz_offset_minutes,
        &internal_sun_info
    );
#if PURRGO_SOUND_FIX_BEEP
    if (!first_fix_obtained) {
        purrgo_sound_play(PURRGO_SOUND_INFO);   /* первый фикс после включения */
    }
#endif
    first_fix_obtained = true;
    sun_countdown_known = true;
    last_sun_update_ms = now_ms;
}

/*
 * ---------------------------------------------------------------------------
 * Отказ узлов (purrgo/hw_health.h, docs/fault-handling.md)
 * ---------------------------------------------------------------------------
 */

static void fault_frame_request(void) {
    s_fault_frame_pending = true;
    render_gate_active = false;
    purrgo_ui_dirty_defer_cancel();
    purrgo_ui_dirty_mark(UI_DIRTY_SCREEN);
}

/*
 * Узел признан неисправным (или проба его возврата не удалась): закрыть то, что с ним связано, и отключить.
 * Закрытие трека - best effort: если карта не отвечает, файл только закрывается без футера GPX, его дочинит
 * gpx_repair при следующем запуске.
 */
static void node_down(purrgo_hw_t hw) {
    switch (hw) {
        case PURRGO_HWF_SD:
            purrgo_logger_stop();
            purrgo_map_shutdown();
            break;
        case PURRGO_HWF_GNSS:
#ifdef GNSS_NAP
            nap_end(purrgo_system_time_ms(), "GNSS node down");   /* дальше узел отключается целиком */
#endif
            purrgo_logger_stop();
            purrgo_gnss_feed_invalidate(&gnss_feed);
            prev_fix = gnss_feed.solution;
            break;
        default:
            break;
    }
    purrgo_platform_node_disable(hw);
}

/* Всё, что ещё питается, отключается: ни один режим не работает. Безвредно вызывать повторно. */
static void halt_power_down(void) {
    purrgo_logger_stop();
    purrgo_gnss_power_off();
    purrgo_map_shutdown();
    purrgo_platform_storage_unmount();
}

static void enter_halt(void) {
    if (current_state != APP_STATE_FAULT_HALT) {
        PURRGO_LOGE("HALT: no working mode left (dead nodes mask 0x%02X)\r\n", (unsigned)purrgo_hw_dead_mask());
#if PURRGO_GNSS_TRACKER_ACTIVE
        if (current_state == APP_STATE_TRACKER_SCREEN_OFF) {
            purrgo_gnss_tracker_stop();
        }
#endif
#ifdef GNSS_NAP
        nap_end(purrgo_system_time_ms(), "halt");
#endif
        current_state = APP_STATE_FAULT_HALT;
        purrgo_gnss_feed_invalidate(&gnss_feed);
        prev_fix = gnss_feed.solution;
        fault_frame_request();
    }
    halt_power_down();
}

/* Режим снова возможен: исправные узлы, отключённые при останове, включаются, прибор возвращается на карту. */
static void leave_halt(void) {
    const uint32_t now = purrgo_system_time_ms();

    PURRGO_LOGI("HALT: a working mode is available again\r\n");
    if (!purrgo_hw_dead(PURRGO_HWF_SD)) {
        (void)purrgo_platform_node_probe(PURRGO_HWF_SD);
    }
    if (!purrgo_hw_dead(PURRGO_HWF_GNSS)) {
        (void)purrgo_platform_node_probe(PURRGO_HWF_GNSS);
        purrgo_gnss_feed_restart(&gnss_feed, now);
        last_gnss_update_ms = now;
    }
    current_state = APP_STATE_MAP;
    s_fault_frame_pending = false;
    purrgo_ui_dirty_defer_cancel();
    purrgo_ui_dirty_mark(UI_DIRTY_SCREEN);
    purrgo_ui_dirty_mark(UI_DIRTY_MAP);
}

/*
 * Выбрать режим по набору исправных узлов: дисплей мёртв - трекер без дисплея, трекеру или читалке не
 * хватает SD или GNSS - карта, ничего не работает - останов.
 */
static void degrade_reevaluate(void) {
    if (!purrgo_hw_any_mode_available()) {
        enter_halt();
        return;
    }
    if (current_state == APP_STATE_FAULT_HALT) {
        leave_halt();
    }

    if (purrgo_hw_dead(PURRGO_HWF_DISPLAY)) {
        /* Режим доступен только один: трекер (GNSS и SD исправны). Экран получит один кадр с причиной. */
        if (current_state != APP_STATE_TRACKER_SCREEN_OFF) {
            current_state = APP_STATE_TRACKER_SCREEN_OFF;
            tracker_mode_entered();
        }
        fault_frame_request();
        return;
    }

    if (current_state == APP_STATE_TRACKER_SCREEN_OFF && !purrgo_hw_mode_available(PURRGO_MODE_TRACKER)) {
        current_state = APP_STATE_MAP;
        tracker_mode_left();
        purrgo_ui_dirty_mark(UI_DIRTY_SCREEN);
    } else if (is_book_state(current_state) && purrgo_hw_dead(PURRGO_HWF_SD)) {
        current_state = APP_STATE_MAP;
        book_mode_left();
        purrgo_ui_dirty_mark(UI_DIRTY_SCREEN);
    }
}

static void health_service(uint32_t now_ms) {
    purrgo_hw_health_events_t ev;

    purrgo_hw_health_service(now_ms, purrgo_supply_storage_blocked(), &ev);
    if ((ev.died | ev.probe_started | ev.probe_failed | ev.recovered) == 0U) {
        return;
    }

    for (unsigned i = 0U; i < PURRGO_HEALTH_NODES; i++) {
        const purrgo_hw_t hw = (purrgo_hw_t)i;
        const uint8_t bit = (uint8_t)(1U << i);

        if ((ev.died & bit) != 0U) {
            purrgo_sound_play(PURRGO_SOUND_ERROR);   /* при SOUND = OFF молчит */
            node_down(hw);
        }
        if ((ev.probe_failed & bit) != 0U) {
            node_down(hw);
        }
        if ((ev.probe_started & bit) != 0U) {
            if (hw == PURRGO_HWF_GNSS) {
                purrgo_gnss_feed_restart(&gnss_feed, now_ms);   /* молчание отсчитывается заново */
                last_gnss_update_ms = now_ms;
            }
            if (!purrgo_platform_node_probe(hw)) {
                purrgo_hw_fault(hw, "probe: the node cannot be switched on");
            }
        }
        if ((ev.recovered & bit) != 0U) {
            purrgo_sound_play(PURRGO_SOUND_INFO);
        }
    }
    degrade_reevaluate();
}

void purrgo_app_tick(uint32_t current_time_ms) {
    /* Сигнал о сбое железа (SD, GNSS, E-Ink, АЦП...), заказанный purrgo_hw_fault(), в том числе из прерывания. */
    purrgo_hw_fault_service();

    /*
     * Напряжение питания: при просадке ниже порога безопасной записи на SD
     * закрываем трек (supply.c). Первым в такте: чем раньше остановим запись,
     * тем больше запас по питанию.
     *
     * Остановка записи (и смена причины) - важное событие: индикатор на карте и
     * в путевом компьютере выводится сразу, без отсрочки перерисовки по данным,
     * чтобы пользователь узнал о стопе до потери трека.
     */
    if (purrgo_supply_tick(current_time_ms) && state_shows_supply_indicator(current_state)) {
        purrgo_ui_dirty_mark(UI_DIRTY_STATUS);
        purrgo_ui_dirty_now(current_time_ms);
    }

    /* Отказ узлов: решение "узел неисправен", отключение, пробы раз в 10 минут, смена режима. */
    health_service(current_time_ms);

    /*
     * Поиск объектов: один проход индекса за такт, между проходами обрабатываются кнопки (BACK
     * отменяет поиск). Список выводится, когда поиск закончен (найдено, пусто или ошибка).
     */
    if (current_state == APP_STATE_MENU_POI_RESULTS && purrgo_poi_search_running()) {
        if (purrgo_poi_search_step() != PURRGO_POI_SEARCH_RUNNING) {
            purrgo_ui_dirty_mark(UI_DIRTY_SCREEN);
        }
    }

    // Умный поиск: пауза набора и порция расчёта за такт; список выводится, когда расчёт закончен.
    if (current_state == APP_STATE_SEARCH && purrgo_search_screen_tick(current_time_ms)) {
        purrgo_ui_dirty_mark(UI_DIRTY_SCREEN);
    }

    // Читалка: запись позиции чтения на SD по тайм-ауту бездействия и очередной шаг поиска по книге.
    if (purrgo_book_reader_tick(current_time_ms)) {
        purrgo_ui_dirty_mark(UI_DIRTY_SCREEN);
    }

    /*
     * Заряд батареи в строке статуса (карта и читалка): общий монитор, опрос
     * раз в PURRGO_BATTERY_STATUS_PERIOD_MS. Перерисовка только при изменении
     * текста и только там, где заряд виден; идёт через общую отсрочку данных.
     */
    if (purrgo_battery_monitor_tick(current_time_ms) && state_shows_battery(current_state)) {
        purrgo_ui_dirty_mark(UI_DIRTY_STATUS);
        purrgo_ui_dirty_defer();
    }
    /* Напряжение батарей выводится на экране Trip computer: перерисовка при смене текста. */
    if (purrgo_battery_monitor_take_voltage_changed() && current_state == APP_STATE_TRIP_COMPUTER) {
        purrgo_ui_dirty_defer();
    }

#if PURRGO_GNSS_TRACKER_ACTIVE
    if (current_state == APP_STATE_TRACKER_SCREEN_OFF) {
        const purrgo_gnss_duty_input_t duty_in = tracker_duty_input();

        purrgo_gnss_tracker_tick(current_time_ms, &duty_in);   /* включение, приём фикса, выключение, паузы */
    }
#endif
#ifdef GNSS_NAP
    nap_service(current_time_ms);   /* навигация без фикса: засып приёмника и выход из него */
#endif
    if (current_state == APP_STATE_TRACKER_SCREEN_OFF && !purrgo_hw_dead(PURRGO_HWF_DISPLAY)) {
        /*
         * Экран трекера обновляется по таймеру: очередное обновление ставится в очередь после каждого вывода.
         * Неисправный дисплей не трогаем: ему положен один кадр с причиной (hw_health.h).
         */
        purrgo_ui_dirty_defer();
    }
    purrgo_gnss_feed_check_timeout(&gnss_feed, current_time_ms, gnss_fix_timeout_ms());

    // Накопленные изменения данных выводим не чаще минимального интервала (на карте он больше).
    uint32_t redraw_interval_ms = PURRGO_UI_MIN_DATA_REDRAW_MS;
    if (current_state == APP_STATE_MAP) {
        redraw_interval_ms = PURRGO_UI_MIN_MAP_REDRAW_MS;
    } else if (current_state == APP_STATE_TRACKER_SCREEN_OFF) {
        redraw_interval_ms = PURRGO_UI_TRACKER_REDRAW_MS;
    }
    purrgo_ui_dirty_set_interval(redraw_interval_ms);
    purrgo_ui_dirty_tick(current_time_ms);

    /*
     * Трекер: новое решение уходит логгеру в том же такте, не дожидаясь секундной сетки. Иначе принятый в конце окна фикс
     * ждал бы следующего пробуждения (до 5 с), а при паузе в 1 с мог быть затёрт первым решением следующего окна.
     */
    const bool tracker_new_fix =
        current_state == APP_STATE_TRACKER_SCREEN_OFF && gnss_feed.fix_seq != tracker_logged_seq;

    if (tracker_new_fix || current_time_ms - last_gnss_update_ms >= 1000U) {
        last_gnss_update_ms = current_time_ms;

        purrgo_app_update(&gnss_feed.solution);
        sun_service(current_time_ms);
        purrgo_utc_hint_service(current_time_ms);
    }
}

/*
 * Диагностика: почему трек ещё не пишется. Строка выводится при смене причины и не чаще раза в
 * 15 с, чтобы по логу было видно, когда пришли фикс и время и что именно держит старт записи.
 */
#define LOGGER_WAIT_LOG_PERIOD_MS 15000U
static bool s_wait_logged;
static uint32_t s_wait_logged_ms;
static uint8_t s_wait_logged_code;

/* Строка диагностики: состояние решения и время UTC из PVT как есть (до проверки tAcc). */
static void log_pvt_time(const char* what, const purrgo_gnss_solution_t* fix) {
    const purrgo_gnss_ubx_status_t* st = purrgo_gnss_ubx_status();
    PURRGO_LOGI("Track: %s, fix=%u time=%u (PVT fixType=%u valid=0x%02X tAcc=%lu ns sv=%u utc=%04u-%02u-%02u %02u:%02u:%02u)\r\n",
                what, (unsigned)fix->valid, (unsigned)fix->time_valid, (unsigned)st->pvt_fix_type,
                (unsigned)st->pvt_valid_flags, (unsigned long)st->pvt_t_acc_ns, (unsigned)st->pvt_num_sv,
                (unsigned)st->pvt_year, (unsigned)st->pvt_month, (unsigned)st->pvt_day,
                (unsigned)st->pvt_hour, (unsigned)st->pvt_min, (unsigned)st->pvt_sec);
}

static void log_logger_wait_reason(const purrgo_gnss_solution_t* fix, uint32_t now_ms,
                                   track_logger_mode_t mode, track_logger_state_t state) {
    if (mode == LOGGER_MODE_OFF || state == LOGGER_STATE_RECORDING) {
        return;
    }
    const uint8_t code = (uint8_t)((fix->valid ? 1U : 0U) | (fix->time_valid ? 2U : 0U));
    if (s_wait_logged && code == s_wait_logged_code &&
        (uint32_t)(now_ms - s_wait_logged_ms) < LOGGER_WAIT_LOG_PERIOD_MS) {
        return;
    }
    s_wait_logged = true;
    s_wait_logged_code = code;
    s_wait_logged_ms = now_ms;
    log_pvt_time("waiting", fix);
}

/*
 * Обслуживание трек-логгера: старт/повторные попытки, запись точек.
 * Вызывается раз в секунду из purrgo_app_update() на всех экранах, кроме читалки.
 */
static void track_logger_service(const purrgo_gnss_solution_t* current_fix) {
    /* SD признана неисправной (hw_health.h): трек не пишется до пробы, раз в 10 минут. */
    if (purrgo_hw_dead(PURRGO_HWF_SD)) {
        return;
    }
    /*
     * Низкое напряжение питания: запись на карту остановлена (supply.c), новые
     * сессии не стартуем и повторных попыток не планируем.
     */
    if (purrgo_supply_storage_blocked()) {
        purrgo_logger_retry_sync(&logger_retry, purrgo_logger_get_state());
        return;
    }

    const uint32_t now = purrgo_system_time_ms();
    track_logger_state_t logger_state = purrgo_logger_get_state();
    const track_logger_mode_t logger_mode = purrgo_logger_get_mode();

    /* Сбой SD во время сессии - без звука, сигнал только при критическом разряде (supply.c). */
    purrgo_logger_retry_observe(&logger_retry, now, logger_state);

    /*
     * Имя файла и метки точек берутся из даты и времени решения, поэтому запись возможна только при
     * действующем времени: приёмник с неизвестным или отвергнутым временем (purrgo_utc_hint_filter())
     * оставляет в полях нули или чужую дату. Без time_valid трек не стартует, а точки не пишутся,
     * пока время не подтвердится (обычно оно приходит вместе с фиксом, секундой раньше или позже).
     */
    if (!current_fix->valid || !current_fix->time_valid) {
        log_logger_wait_reason(current_fix, now, logger_mode, logger_state);
        return;
    }
    if (s_wait_logged) {
        s_wait_logged = false;
        if (logger_mode != LOGGER_MODE_OFF && logger_state != LOGGER_STATE_RECORDING) {
            log_pvt_time("ready", current_fix);
        }
    }

    if (logger_mode != LOGGER_MODE_OFF &&
        (logger_state == LOGGER_STATE_IDLE || logger_state == LOGGER_STATE_ERROR) &&
        purrgo_logger_retry_start_allowed(&logger_retry, now)) {
        if (purrgo_logger_start(current_fix)) {
            PURRGO_LOG("Track logging started\n\r");
            logger_state = purrgo_logger_get_state();
            purrgo_logger_retry_on_start_ok(&logger_retry, now, logger_state);
        } else {
            purrgo_logger_retry_on_start_failed(&logger_retry, now);
        }
    }

    if (logger_state == LOGGER_STATE_RECORDING) {
        // Передаем координаты в фильтр (он сам решит, записывать ли точку)
        if (purrgo_logger_add_point(current_fix)) {
            purrgo_ui_dirty_mark(UI_DIRTY_TRACK);
            /*
             * Сам флаг TRACK экран не перерисовывает: без этого новые
             * отрезки ждали бы, пока маркёр сместится или сменится
             * минута. Перерисовка ставится в очередь и выводится не
             * чаще PURRGO_UI_MIN_DATA_REDRAW_MS, как остальные данные.
             */
            if (current_state == APP_STATE_MAP) {
                purrgo_ui_dirty_defer();
            }
        }
    }
}

/*
 * Политика перерисовки по данным раз в секунду.
 *   - смена валидности фикса: сразу (важное событие для пользователя);
 *   - остальное (время, смещение маркера, скорость/высота/спутники на
 *     экране Trip computer): откладывается до минимального интервала
 *     и учитывается только при заметном изменении значения
 *     (ui/app_data_change.h).
 * В конце запоминает fix как prev_fix: следующий вызов сравнивает с ним.
 */
static void update_redraw_policy(const purrgo_gnss_solution_t* fix, bool trip_info_changed) {
    const bool valid_changed = fix->valid != prev_fix.valid;
    /* Часы меняются и при смене минуты, и при пропадании/появлении времени (прочерки <-> время). */
    const bool clock_changed = fix->time_valid != prev_fix.time_valid ||
                               (fix->time_valid && (fix->minutes != prev_fix.minutes || fix->hours != prev_fix.hours));

    if (valid_changed) {
        purrgo_ui_dirty_now(purrgo_system_time_ms());
    }

    // Эталон сравнения позиции: на карте - нарисованный маркер, иначе - уже отправленная на вывод позиция.
    bool data_changed = clock_changed ||
                        purrgo_app_data_change_pos_moved(&data_change, current_state == APP_STATE_MAP, fix);

    if (current_state == APP_STATE_TRIP_COMPUTER) {
        if (trip_info_changed) {
            data_changed = true;
        }
        if (purrgo_app_data_change_trip_changed(&data_change, fix, purrgo_wpt_nav())) {
            data_changed = true;
        }
    }

    if (data_changed) {
        purrgo_ui_dirty_defer();
        // Отправленные на экран значения запоминаем в момент постановки в очередь.
        purrgo_app_data_change_commit(&data_change, fix);
    }

    if (valid_changed || clock_changed) {
        purrgo_ui_dirty_mark(UI_DIRTY_STATUS);
    }

    static track_logger_state_t prev_rec_state = LOGGER_STATE_IDLE;
    if (purrgo_logger_get_state() != prev_rec_state) {
        prev_rec_state = purrgo_logger_get_state();
        purrgo_ui_dirty_mark(UI_DIRTY_SCREEN);
        purrgo_ui_dirty_mark(UI_DIRTY_STATUS);
    }

    prev_fix = *fix;
}

#if PURRGO_GNSS_FIX_LOG
/* Градусы * 1e7 -> \"-12.3456789\" без плавающей точки. */
static void fix_log_degrees(char *out, size_t size, int32_t deg_1e7) {
    const bool neg = deg_1e7 < 0;
    const uint32_t a = neg ? (uint32_t)(-(int64_t)deg_1e7) : (uint32_t)deg_1e7;

    snprintf(out, size, "%s%lu.%07lu", neg ? "-" : "", (unsigned long)(a / 10000000UL), (unsigned long)(a % 10000000UL));
}

/*
 * Шаг 9.1.18: одна строка в консоль на появление фикса, в том числе в Release (purrgo_logger_write напрямую, мимо
 * PURRGO_LOG_LEVEL). Своя метка прежнего состояния: prev_fix пересоздаётся в других местах (отказ, читалка).
 */
static void log_fix_obtained(const purrgo_gnss_solution_t* fix) {
    static bool s_fix_logged;
    char lat[16];
    char lon[16];
    char acc[16];
    char utc[32];

    if (!fix->valid) {
        s_fix_logged = false;
        return;
    }
    if (s_fix_logged) {
        return;
    }
    s_fix_logged = true;
    fix_log_degrees(lat, sizeof lat, fix->lat_1e7);
    fix_log_degrees(lon, sizeof lon, fix->lon_1e7);
    if (fix->acc_valid) {
        snprintf(acc, sizeof acc, "%lu m", (unsigned long)((fix->hacc_mm + 500U) / 1000U));
    } else {
        snprintf(acc, sizeof acc, "?");
    }
    if (fix->time_valid) {
        snprintf(utc, sizeof utc, "20%02u-%02u-%02u %02u:%02u:%02u", (unsigned)fix->year, (unsigned)fix->month,
                 (unsigned)fix->day, (unsigned)fix->hours, (unsigned)fix->minutes, (unsigned)fix->seconds);
    } else {
        snprintf(utc, sizeof utc, "time ?");
    }
    purrgo_logger_write("GNSS FIX: lat %s lon %s alt %ld m, sv %u, type %uD, hAcc %s, HDOP %ld.%02ld, UTC %s\r\n", lat, lon,
                        (long)fix->alt_m, (unsigned)fix->satellites_tracked, (unsigned)fix->fix_type, acc,
                        (long)(fix->hdop_100 / 100), (long)(fix->hdop_100 % 100), utc);
}
#endif /* PURRGO_GNSS_FIX_LOG */

void purrgo_app_update(const purrgo_gnss_solution_t* current_fix) {
    /*
     * В режиме чтения GNSS выключен, трек не пишется, а экран не зависит от
     * времени и позиции: любая перерисовка здесь только тратит заряд.
     */
    if (is_book_state(current_state) || current_state == APP_STATE_FAULT_HALT) {
        return;
    }
#if PURRGO_GNSS_FIX_LOG
    log_fix_obtained(current_fix);
#endif

    /*
     * Трекер с отключённым дисплеем: работает только запись трека. Всё, что
     * могло бы вызвать перерисовку (смена фикса, минуты, смещение маркера,
     * состояние логгера), пропускается: каждое обновление e-ink - это расход
     * заряда. Экран обновляется только по таймеру (purrgo_app_tick,
     * PURRGO_UI_TRACKER_REDRAW_MS) и берёт итоги и сбои у логгера при выводе.
     */
    if (current_fix->valid && current_fix->time_valid) {
        last_fix_time = *current_fix;
        last_fix_time_known = true;
    }

    if (current_state == APP_STATE_TRACKER_SCREEN_OFF) {
        prev_fix = *current_fix;
        if (gnss_feed.fix_seq != tracker_logged_seq) {
            tracker_logged_seq = gnss_feed.fix_seq;
            track_logger_service(current_fix);
        } else {
            /* Нового решения нет: обслуживаем логгер (повторы, состояние), точку не подаём. */
            static const purrgo_gnss_solution_t no_fix;
            track_logger_service(&no_fix);
        }
        return;
    }

    if (current_fix->valid) {
        last_pos_known = true;
        last_pos_lat_1e7 = current_fix->lat_1e7;
        last_pos_lon_1e7 = current_fix->lon_1e7;
    }

    /* Расстояние и пеленг до цели (раз в секунду, вместе с остальными данными). */
    purrgo_wpt_update(current_fix);

    /*
     * Снимок данных путевого компьютера (дистанция трека, точность, помехи) - раз в
     * секунду на любом экране, чтобы при открытии экрана данные уже были свежими.
     */
    purrgo_trip_computer_update(current_fix);
    const bool trip_info_changed = purrgo_trip_computer_take_changed();

    update_redraw_policy(current_fix, trip_info_changed);
    track_logger_service(current_fix);

    // Диспетчеризация фоновой логики приложения в зависимости от активного экрана
    switch (current_state) {
        case APP_STATE_MAP:
            purrgo_map_controller_update(current_fix);
            break;

        case APP_STATE_TRIP_COMPUTER:
            break;  // снимок путевого компьютера обновлён выше, одинаково для всех экранов

        case APP_STATE_MENU_MAIN:
        case APP_STATE_MENU_CONFIG:
        case APP_STATE_MENU_DIR_SELECT:
        case APP_STATE_MENU_MAP_LAYERS:
        case APP_STATE_MENU_ROUTE_SELECT:
        case APP_STATE_MENU_WPT_SELECT:
        case APP_STATE_MENU_POI_CATEGORY:
        case APP_STATE_MENU_POI_RESULTS:
        case APP_STATE_SEARCH:
            break;  // меню не требует периодического обновления

        case APP_STATE_BOOK_LIST:
        case APP_STATE_BOOK_READ:
        case APP_STATE_BOOK_SEARCH_INPUT:
        case APP_STATE_TRACKER_SCREEN_OFF:
        case APP_STATE_FAULT_HALT:
            break;  // обработано выше (ранний выход)
    }
}
