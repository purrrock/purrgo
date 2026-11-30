#include "purrgo/app_ui.h"
#include "purrgo/app_fsm.h"
#include "ui_map.h"
#include "ui_trip.h"
#include "ui_menu_main.h"
#include "ui_dir_select.h"
#include "ui_wpt_select.h"
#include "ui_poi_results.h"
#include "ui_map_layers.h"
#include "ui_book.h"
#include "ui_search.h"
#include "purrgo/ui/ui_dirty.h"
#include "purrgo/hw_health.h"
#include "purrgo/hw_fault.h"
#include "purrgo/purrgo_format.h"
#include "purrgo/supply.h"
#include "purrgo/track_logger.h"
#include "purrgo/tracker_status.h"
#include "purrgo/purrgo_time.h"
#include "purrgo/config.h"

#include "purrgo/gfx_text.h"
#include "purrgo/gfx_rect.h"
#include "purrgo/hardware_config.h"
#include "purrgo/display_hal.h"
#include <stdbool.h>
#include <string.h>

int dbg_map_render_calls = 0;

static bool s_full_refresh_requested = false;

/* Данные последнего purrgo_app_ui_render() для финального экрана выключения. */
static gfx_context_t* s_last_gfx = NULL;
static purrgo_gnss_solution_t s_last_gnss;
static purrgo_sun_info_t s_last_sun;
static bool s_power_off_screen = false;
static purrgo_state_t prev_state = APP_STATE_MAP;

#define POWER_OFF_TEXT "POWER OFF"

/*
 * Режим дисплея по экрану: карта - 4 уровня серого, меню и маршрутный
 * компьютер - 1 бит (быстрое частичное обновление).
 */
static display_mode_t ui_display_mode(purrgo_state_t state)
{
    return (state == APP_STATE_MAP) ? DISPLAY_MODE_GRAY4 : DISPLAY_MODE_MONO;
}

/*
 * Экран режима трекера с отключённым дисплеем: состояние записи и итоги трека. Перерисовывается раз в
 * PURRGO_UI_TRACKER_REDRAW_MS (app_fsm.c), между обновлениями e-ink хранит картинку без питания. Шрифт 6x8 px,
 * строка - не более 29 символов.
 */
#define TRACKER_LABEL_X  6
#define TRACKER_VALUE_X  60

static void ui_draw_centered(gfx_context_t* gfx, int16_t y, const char* text)
{
    const int16_t w = (int16_t)(6 * strlen(text));

    gfx_draw_string(gfx, (int16_t)((PURRGO_HW_DISPLAY_WIDTH_PX - w) / 2), y, text);
}

/*
 * Кадры с предупреждением о сбое (hw_health.h): трекер при неисправном дисплее и полный останов. Как и экран
 * трекера, рисуются один раз. Дисплей может уже не отвечать: это последняя попытка показать причину.
 */
static void ui_draw_fault_bars(gfx_context_t* gfx, const char* title)
{
    gfx_set_color(gfx, BLACK, WHITE);
    gfx_clear(gfx);
    gfx_set_color(gfx, WHITE, BLACK);
    gfx_fill_rect(gfx, 0, 0, PURRGO_HW_DISPLAY_WIDTH_PX, 9);
    ui_draw_centered(gfx, 1, title);
    gfx_fill_rect(gfx, 0, (int16_t)(PURRGO_HW_DISPLAY_HEIGHT_PX - 9), PURRGO_HW_DISPLAY_WIDTH_PX, 9);
    ui_draw_centered(gfx, (int16_t)(PURRGO_HW_DISPLAY_HEIGHT_PX - 8), title);
    gfx_set_color(gfx, BLACK, WHITE);
    gfx_draw_rect(gfx, 8, 40, (int16_t)(PURRGO_HW_DISPLAY_WIDTH_PX - 16), 110);
}

static void ui_render_display_fault(gfx_context_t* gfx)
{
    ui_draw_fault_bars(gfx, "DISPLAY FAULT");
    ui_draw_centered(gfx, 56, "DISPLAY IS BROKEN");
    ui_draw_centered(gfx, 68, "AND SWITCHED OFF");
    ui_draw_centered(gfx, 92, "TRACKER MODE:");
    ui_draw_centered(gfx, 104, "TRACK RECORDING");
    ui_draw_centered(gfx, 116, "CONTINUES");
    ui_draw_centered(gfx, 168, "TO POWER OFF PRESS");
    ui_draw_centered(gfx, 180, "K1 + K4");
    ui_draw_centered(gfx, 192, "TOGETHER");
}

static void ui_render_halt(gfx_context_t* gfx)
{
    int16_t y = 80;

    ui_draw_fault_bars(gfx, "DEVICE FAULT");
    ui_draw_centered(gfx, 56, "NO WORKING MODE");
    if (purrgo_hw_dead(PURRGO_HWF_SD)) {
        ui_draw_centered(gfx, y, "SD CARD FAULT");
        y = (int16_t)(y + 12);
    }
    if (purrgo_hw_dead(PURRGO_HWF_GNSS)) {
        ui_draw_centered(gfx, y, "GNSS FAULT");
        y = (int16_t)(y + 12);
    }
    if (purrgo_hw_dead(PURRGO_HWF_DISPLAY)) {
        ui_draw_centered(gfx, y, "DISPLAY FAULT");
    }
    ui_draw_centered(gfx, 168, "SD AND GNSS ARE TRIED");
    ui_draw_centered(gfx, 180, "EVERY 10 MIN");
    ui_draw_centered(gfx, 204, "TO RESTART SWITCH");
    ui_draw_centered(gfx, 216, "BATTERIES OFF AND ON");
}

static void ui_tracker_row(gfx_context_t* gfx, int16_t y, const char* label, const char* value)
{
    gfx_draw_string(gfx, TRACKER_LABEL_X, y, label);
    gfx_draw_string(gfx, TRACKER_VALUE_X, y, value);
}

/* Дистанция: до километра - метры, дальше километры с двумя знаками. */
static void ui_tracker_format_distance(char* out, size_t size, uint32_t metres)
{
    if (metres < 1000U) {
        (void)purrgo_snprintf(out, size, "%u M", (unsigned)metres);
    } else {
        (void)purrgo_snprintf(out, size, "%u.%02u KM", (unsigned)(metres / 1000U),
                              (unsigned)((metres % 1000U) / 10U));
    }
}

static void ui_render_tracker_off(gfx_context_t* gfx)
{
    if (purrgo_hw_dead(PURRGO_HWF_DISPLAY)) {
        ui_render_display_fault(gfx);
        return;
    }
    purrgo_logger_stats_t stats;
    purrgo_tracker_status_in_t in;
    char text[32];

    purrgo_logger_get_stats(&stats);
    in.logger_mode = purrgo_logger_get_mode();
    in.logger_state = purrgo_logger_get_state();
    in.storage_full = stats.storage_full;
    in.sd_fault = purrgo_hw_fault_active(PURRGO_HWF_SD) || purrgo_hw_dead(PURRGO_HWF_SD);
    in.supply_blocked = purrgo_supply_storage_blocked();
    in.gnss_fault = purrgo_hw_fault_active(PURRGO_HWF_GNSS) || purrgo_hw_dead(PURRGO_HWF_GNSS);
    in.gnss_fix = s_last_gnss.valid;

    gfx_set_color(gfx, BLACK, WHITE);
    gfx_clear(gfx);

    /* Инверсные полосы сверху и снизу. */
    gfx_set_color(gfx, WHITE, BLACK);
    gfx_fill_rect(gfx, 0, 0, PURRGO_HW_DISPLAY_WIDTH_PX, 9);
    ui_draw_centered(gfx, 1, "TRACKER MODE");
    gfx_fill_rect(gfx, 0, (int16_t)(PURRGO_HW_DISPLAY_HEIGHT_PX - 9),
                  PURRGO_HW_DISPLAY_WIDTH_PX, 9);
    ui_draw_centered(gfx, (int16_t)(PURRGO_HW_DISPLAY_HEIGHT_PX - 8), "TRACKER MODE");
    gfx_set_color(gfx, BLACK, WHITE);

    /* Состояние: запись и GNSS. */
    ui_tracker_row(gfx, 20, "REC", purrgo_tracker_rec_text(purrgo_tracker_rec_status(&in)));
    ui_tracker_row(gfx, 32, "GNSS", purrgo_tracker_gnss_text(purrgo_tracker_gnss_status(&in)));
    {
        /* Дата и время последнего фикса по часовому поясу пользователя. */
        purrgo_gnss_solution_t utc, local;

        if (purrgo_app_get_last_fix_time(&utc) &&
            purrgo_time_apply_timezone(&utc, &local, app_config.tz_offset_minutes)) {
            (void)purrgo_snprintf(text, sizeof text, "%02u.%02u %02u:%02u", (unsigned)local.day,
                                  (unsigned)local.month, (unsigned)local.hours, (unsigned)local.minutes);
        } else {
            (void)purrgo_snprintf(text, sizeof text, "NO FIX YET");
        }
        ui_tracker_row(gfx, 44, "LAST FIX", text);
    }

    /* Итоги трека. */
    (void)purrgo_snprintf(text, sizeof text, "%u", (unsigned)stats.points);
    ui_tracker_row(gfx, 64, "POINTS", text);
    ui_tracker_format_distance(text, sizeof text, stats.distance_m);
    ui_tracker_row(gfx, 76, "TRACK", text);
    if (stats.last_valid) {
        (void)purrgo_snprintf(text, sizeof text, "%02u.%02u %02u:%02u", (unsigned)stats.last_day,
                              (unsigned)stats.last_month, (unsigned)stats.last_hours,
                              (unsigned)stats.last_minutes);
    } else {
        (void)purrgo_snprintf(text, sizeof text, "NO POINTS YET");
    }
    ui_tracker_row(gfx, 88, "LAST PT", text);

    /* Неисправность: заметная инверсная полоса. */
    if (!purrgo_tracker_status_ok(&in)) {
        gfx_set_color(gfx, WHITE, BLACK);
        gfx_fill_rect(gfx, 0, 110, PURRGO_HW_DISPLAY_WIDTH_PX, 11);
        ui_draw_centered(gfx, 112, "ATTENTION: CHECK DEVICE");
        gfx_set_color(gfx, BLACK, WHITE);
    }

    gfx_draw_rect(gfx, 8, 132, (int16_t)(PURRGO_HW_DISPLAY_WIDTH_PX - 16), 42);
    ui_draw_centered(gfx, 142, "SCREEN IS OFF, UPDATED");
    (void)purrgo_snprintf(text, sizeof text, "EVERY %u MIN",
                          (unsigned)(PURRGO_UI_TRACKER_REDRAW_MS / 60000U));
    ui_draw_centered(gfx, 154, text);

    ui_draw_centered(gfx, 190, "TO EXIT PRESS");
    ui_draw_centered(gfx, 202, "K1 + K4");
    ui_draw_centered(gfx, 214, "TOGETHER");
}

bool purrgo_app_ui_is_power_off(void)
{
    return s_power_off_screen;
}

void purrgo_app_ui_request_full_refresh(void)
{
    s_full_refresh_requested = true;
}

static void ui_draw_key_hints(gfx_context_t* gfx, purrgo_state_t state, bool mark_region)
{
    int16_t y = PURRGO_HW_DISPLAY_HEIGHT_PX - 8;

    /* Clear the bottom area */
    if (s_power_off_screen) {
        /*
         * Инверсная нижняя строка вместо подсказок кнопок. Высота 9 строк
         * (как у верхней строки статуса): карта заканчивается на y = H - 9.
         * Область не регистрируется: экран выключения обновляется целиком.
         */
        int16_t bar_y = (int16_t)(PURRGO_HW_DISPLAY_HEIGHT_PX - 9);
        int16_t text_w = (int16_t)(6 * (sizeof(POWER_OFF_TEXT) - 1));

        gfx_set_color(gfx, WHITE, BLACK);
        gfx_fill_rect(gfx, 0, bar_y, PURRGO_HW_DISPLAY_WIDTH_PX, 9);
        gfx_draw_string(gfx, (int16_t)((PURRGO_HW_DISPLAY_WIDTH_PX - text_w) / 2),
                        (int16_t)(y + 1), POWER_OFF_TEXT);
        gfx_set_color(gfx, BLACK, WHITE);
        (void)mark_region;
        return;
    }

    gfx_set_color(gfx, BLACK, WHITE);
    gfx_fill_rect(gfx, 0, y, PURRGO_HW_DISPLAY_WIDTH_PX, 8);

    gfx_set_color(gfx, BLACK, WHITE);

    const char* k1 = "";
    const char* k2 = "";
    const char* k3 = "";
    const char* k4 = "";

    switch (state) {
        case APP_STATE_MAP:
            k1 = "\x1B" "/-";
            k2 = "\x1A" "/+";
            k3 = "\x18" "/CNT";
            k4 = "\x19" "/NXT";
            break;

        case APP_STATE_TRIP_COMPUTER:
            k4 = "NXT";
            break;

        case APP_STATE_MENU_MAIN:
        case APP_STATE_MENU_CONFIG:
        case APP_STATE_MENU_DIR_SELECT:
        case APP_STATE_MENU_MAP_LAYERS:
        case APP_STATE_MENU_ROUTE_SELECT:
        case APP_STATE_MENU_WPT_SELECT:
        case APP_STATE_MENU_POI_CATEGORY:
            k1 = "\x18";
            k2 = "\x19";
            k3 = "SEL";
            k4 = "BCK";
            break;

        case APP_STATE_MENU_POI_RESULTS:
            k1 = "\x18";
            k2 = "\x19";
            k3 = "MAP/WPT";   /* SEL - показать на карте, долгое SEL - сделать целью */
            k4 = "BCK";
            break;

        case APP_STATE_BOOK_LIST:
            k1 = "\x18";
            k2 = "\x19";
            k3 = "OPN";
            k4 = "BCK";
            break;

        default:
            break;
    }

    int16_t step = PURRGO_HW_DISPLAY_WIDTH_PX / 4;

    if (k1[0]) gfx_draw_string(gfx, 2, (int16_t)(y + 1), k1);
    if (k2[0]) gfx_draw_string(gfx, (int16_t)(2 + step), (int16_t)(y + 1), k2);
    if (k3[0]) gfx_draw_string(gfx, (int16_t)(2 + step * 2), (int16_t)(y + 1), k3);
    if (k4[0]) gfx_draw_string(gfx, (int16_t)(2 + step * 3), (int16_t)(y + 1), k4);

    /*
     * Подсказки статичны для данного экрана, поэтому на экране карты
     * область помечается как изменённая только при смене экрана: все
     * остальные обновления карты (маркер, трек, строка статуса) сами
     * регистрируют свои области. Раньше любой проход render (например,
     * смена скорости) через эту отметку превращался в физический
     * refresh (на E-Ink - полный).
     *
     * Для остальных экранов см. вызов в purrgo_app_ui_render().
     */
    if (mark_region) {
        display_refresh_region(
            0,
            y,
            PURRGO_HW_DISPLAY_WIDTH_PX,
            8
        );
    }
}

void purrgo_app_ui_render(
    gfx_context_t* gfx,
    const purrgo_gnss_solution_t* gnss,
    const purrgo_sun_info_t* sun
) {
    purrgo_state_t current_state = purrgo_app_get_state();

    s_last_gfx = gfx;
    if (gnss != NULL) {
        s_last_gnss = *gnss;
    }
    if (sun != NULL) {
        s_last_sun = *sun;
    }

    /*
     * Общий флаг забирается до отрисовки: всё, что изменится во время
     * прохода, взведёт его заново и приведёт к следующему проходу.
     */
    purrgo_ui_dirty_clear(UI_DIRTY_SCREEN);

    /*
     * Режим дисплея выбирается до отрисовки и до refresh/flush: при смене
     * режима платформа сама сделает полное обновление.
     */
    display_set_mode(ui_display_mode(current_state));

    switch (current_state) {
        case APP_STATE_MENU_MAIN:
            if (prev_state != APP_STATE_MENU_MAIN) {
                ui_menu_main_reset();
            }
            ui_render_menu_main(gfx);
            break;
        case APP_STATE_MENU_CONFIG:
            if (prev_state != APP_STATE_MENU_CONFIG) {
                ui_menu_config_reset();
            }
            ui_render_menu_config(gfx);
            break;
        case APP_STATE_TRIP_COMPUTER:
            if (prev_state != APP_STATE_TRIP_COMPUTER) {
                ui_trip_render_grid(gfx);
            }
            ui_trip_render_values(gfx, gnss, sun);
            /*
             * Экран не регистрирует изменённые области сам: значения
             * меняются по всей площади, поэтому обновляется весь экран.
             * В 1-bit режиме это частичное обновление без мигания.
             */
            display_refresh_region(0, 0, PURRGO_HW_DISPLAY_WIDTH_PX,
                                   PURRGO_HW_DISPLAY_HEIGHT_PX);
            break;
        case APP_STATE_MAP:
            ui_render_map(gfx, gnss, sun);
            break;
        case APP_STATE_MENU_DIR_SELECT:
            if (prev_state != APP_STATE_MENU_DIR_SELECT) {
                ui_menu_dir_select_reset();
            }
            ui_render_menu_dir_select(gfx);
            break;
        case APP_STATE_MENU_ROUTE_SELECT:
            if (prev_state != APP_STATE_MENU_ROUTE_SELECT) {
                ui_menu_dir_select_reset();
            }
            ui_render_menu_route_select(gfx);
            break;
        case APP_STATE_MENU_WPT_SELECT:
            if (prev_state != APP_STATE_MENU_WPT_SELECT) {
                ui_menu_wpt_select_reset();
            }
            ui_render_menu_wpt_select(gfx);
            break;
        case APP_STATE_MENU_POI_CATEGORY:
            if (prev_state != APP_STATE_MENU_POI_CATEGORY) {
                ui_menu_poi_category_reset();
            }
            ui_render_menu_poi_category(gfx);
            break;
        case APP_STATE_MENU_POI_RESULTS:
            if (prev_state != APP_STATE_MENU_POI_RESULTS) {
                ui_poi_results_reset();
            }
            ui_render_poi_results(gfx);
            break;
        case APP_STATE_MENU_MAP_LAYERS:
            if (prev_state != APP_STATE_MENU_MAP_LAYERS) {
                ui_menu_map_layers_reset();
            }
            ui_render_menu_map_layers(gfx);
            break;
        case APP_STATE_SEARCH:
            if (prev_state != APP_STATE_SEARCH || s_full_refresh_requested) {
                ui_search_reset();   /* экран мог быть перерисован другим режимом */
            }
            ui_render_search(gfx);
            break;
        case APP_STATE_BOOK_LIST:
            if (prev_state != APP_STATE_BOOK_LIST) {
                ui_book_list_reset();
            }
            ui_render_book_list(gfx);
            break;
        case APP_STATE_BOOK_READ:
            if (prev_state != APP_STATE_BOOK_READ || s_full_refresh_requested) {
                ui_book_read_reset();   /* экран мог быть перерисован другим режимом */
            }
            ui_render_book_read(gfx);
            break;
        case APP_STATE_BOOK_SEARCH_INPUT:
            if (prev_state != APP_STATE_BOOK_SEARCH_INPUT || s_full_refresh_requested) {
                ui_book_search_reset();
            }
            ui_render_book_search(gfx);
            break;
        case APP_STATE_TRACKER_SCREEN_OFF:
            ui_render_tracker_off(gfx);
            /* Значения меняются по всему экрану: обновляется весь экран (после первого полного - частично). */
            if (!purrgo_hw_dead(PURRGO_HWF_DISPLAY)) {
                display_refresh_region(0, 0, PURRGO_HW_DISPLAY_WIDTH_PX, PURRGO_HW_DISPLAY_HEIGHT_PX);
            }
            break;
        case APP_STATE_FAULT_HALT:
            ui_render_halt(gfx);
            break;
        default:
            break;
    }

    /*
     * Подсказки кнопок статичны для экрана: область помечается только при смене
     * экрана. Меню сами регистрируют изменившиеся строки (ui_rows.h), Trip
     * computer обновляет весь экран. Раньше на каждом проходе меню подсказки
     * расширяли окно частичного обновления от изменившейся строки до низа экрана.
     */
    /*
     * Экран чтения целиком занят текстом (33 строки), экран трекера - своим
     * предупреждением, экранная клавиатура рисует подсказки сама: общих подсказок
     * кнопок на них нет.
     */
    if (current_state != APP_STATE_BOOK_READ &&
        current_state != APP_STATE_BOOK_SEARCH_INPUT &&
        current_state != APP_STATE_SEARCH &&
        current_state != APP_STATE_TRACKER_SCREEN_OFF &&
        current_state != APP_STATE_FAULT_HALT) {
        ui_draw_key_hints(gfx, current_state, current_state != prev_state);
    }

    const bool fault_frame = current_state == APP_STATE_FAULT_HALT ||
        (current_state == APP_STATE_TRACKER_SCREEN_OFF && purrgo_hw_dead(PURRGO_HWF_DISPLAY));

    if (current_state != prev_state || s_full_refresh_requested || fault_frame) {
        display_refresh();
        ui_map_full_refresh_done();
    } else {
        display_flush();
    }

    s_full_refresh_requested = false;

    /* Кадр с предупреждением о сбое нарисован: больше перерисовок не просим. */
    if (fault_frame) {
        purrgo_app_ui_fault_frame_done();
    }

    prev_state = current_state;
}

bool purrgo_app_ui_render_power_off(void)
{
    if (s_last_gfx == NULL) {
        return false;
    }

    s_power_off_screen = true;

    /* Экран выключения - это карта: режим 4 gray (не зависит от текущего экрана). */
    display_set_mode(DISPLAY_MODE_GRAY4);

    /*
     * Показываем карту независимо от текущего экрана (выключение из меню):
     * карта и строка статуса перерисовываются целиком.
     */
    purrgo_ui_dirty_mark(UI_DIRTY_MAP);
    purrgo_ui_dirty_mark(UI_DIRTY_STATUS);
    ui_render_map(s_last_gfx, &s_last_gnss, &s_last_sun);
    ui_draw_key_hints(s_last_gfx, APP_STATE_MAP, false);

    /* Платформа сделает полный refresh сама. */
    s_full_refresh_requested = false;
    return true;
}

void purrgo_app_ui_reset(void)
{
    s_last_gfx = NULL;
    memset(&s_last_gnss, 0, sizeof(s_last_gnss));
    memset(&s_last_sun, 0, sizeof(s_last_sun));
    s_power_off_screen = false;
    s_full_refresh_requested = false;
    prev_state = APP_STATE_MAP;
    ui_map_reset();
    purrgo_ui_dirty_mark(UI_DIRTY_MAP);
    purrgo_ui_dirty_mark(UI_DIRTY_STATUS);
}
