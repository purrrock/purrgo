#include "ui_poi_results.h"
#include "purrgo/gfx_icon.h"
#include "purrgo/gfx_rect.h"
#include "purrgo/gfx_text.h"
#include "purrgo/hardware_config.h"
#include "purrgo/menu_controller.h"
#include "purrgo/pgo_text.h"
#include "purrgo/poi_search.h"
#include "purrgo/purrgo_format.h"
#include "purrgo/purrgo_poi_icons.h"
#include "purrgo/waypoint.h"
#include "search_common.h"
#include "ui_rows.h"
#include <string.h>

#define LIST_X0    10
#define LIST_Y0    25
#define ROW_H      UI_SEARCH_ROW_H

/* Состояние, нарисованное в прошлый проход: смена (поиск -> список) обновляет экран целиком. */
#define STATE_NONE (-1)

static ui_rows_t s_rows;
static int s_last_state = STATE_NONE;

void ui_poi_results_reset(void)
{
    ui_rows_reset(&s_rows);
    s_last_state = STATE_NONE;
}

static void draw_row(gfx_context_t* gfx, int shown, int index, bool selected)
{
    const size_t i = (size_t)index;
    ui_search_row_t row = {
        /* Название уже в PurrGO-256 (так оно хранится в pois.db): перекодировать нельзя. */
        .name        = purrgo_poi_search_name(i),
        .dist_m      = purrgo_poi_search_distance_m(i),
        .azimuth_deg = purrgo_poi_search_azimuth_deg(i),
        .layer       = 0,
        .type        = purrgo_poi_search_type(i),
        .glyph       = '\0',
    };

    ui_search_draw_row(gfx, &s_rows, LIST_Y0, shown, selected, &row);
}

void ui_render_poi_results(gfx_context_t* gfx)
{
    char title[48];

    gfx_set_color(gfx, BLACK, WHITE);
    gfx_clear(gfx);
    gfx_set_color(gfx, BLACK, WHITE);

    purrgo_snprintf(title, sizeof title, "%s",
                    purrgo_poi_category_title(purrgo_poi_search_category()));
    purrgo_utf8_to_pgo_inplace(title);
    gfx_draw_string(gfx, LIST_X0, 10, title);

    const purrgo_poi_search_state_t state = purrgo_poi_search_state();

    ui_rows_begin(&s_rows, LIST_Y0, ROW_H);

    int shown = 0;
    char info[40];

    if (state == PURRGO_POI_SEARCH_DONE && purrgo_poi_search_count() > 0u) {
        const int count   = menu_app_get_poi_result_count();
        const int cursor  = menu_app_get_poi_result_cursor();
        const int top     = menu_app_get_poi_result_top();
        const int visible = menu_app_get_poi_result_visible();

        for (int i = top; i < count && shown < visible; i++, shown++) {
            draw_row(gfx, shown, i, i == cursor);
        }

        gfx_set_color(gfx, BLACK, WHITE);
        purrgo_snprintf(info, sizeof info, "%d/%d %s r=%u km", cursor + 1, count,
                        purrgo_search_origin_text(purrgo_poi_search_origin()),
                        (unsigned)purrgo_poi_search_radius_km());
        gfx_draw_string(gfx, LIST_X0, (int16_t)(LIST_Y0 + shown * ROW_H + 6), info);
    }
    else {
        const char* line1 = "";
        const char* line2 = "";

        if (state == PURRGO_POI_SEARCH_RUNNING) {
            line1 = "Searching...";
        }
        else if (state == PURRGO_POI_SEARCH_DONE) {
            line1 = "Nothing found";
            purrgo_snprintf(info, sizeof info, "within %u km",
                            (unsigned)PURRGO_POI_SEARCH_MAX_RADIUS_KM);
            line2 = info;
        }
        else {
            line1 = "Search failed";
            line2 = "Check pois.idx in map dir";
        }

        gfx_draw_string(gfx, LIST_X0, LIST_Y0, line1);
        gfx_draw_string(gfx, LIST_X0, (int16_t)(LIST_Y0 + ROW_H), line2);
        if (state == PURRGO_POI_SEARCH_RUNNING || state == PURRGO_POI_SEARCH_DONE) {
            char from[32];

            purrgo_snprintf(from, sizeof from, "From: %s", purrgo_search_origin_text(purrgo_poi_search_origin()));
            gfx_draw_string(gfx, LIST_X0, (int16_t)(LIST_Y0 + 2 * ROW_H), from);
        }
    }

    ui_rows_end(&s_rows, shown);

    /*
     * Смена вида (поиск -> список или сообщение): текст вне строк списка тоже изменился, поэтому
     * обновляется весь экран (в 1-bit режиме это частичное обновление без мигания). Движение
     * курсора и прокрутка списка обновляют только изменившиеся строки (ui_rows.h).
     */
    if (s_last_state != (int)state) {
        s_last_state = (int)state;
        display_refresh_region(0, 0, PURRGO_HW_DISPLAY_WIDTH_PX, PURRGO_HW_DISPLAY_HEIGHT_PX);
    }
}
