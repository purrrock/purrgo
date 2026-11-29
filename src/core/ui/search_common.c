#include "search_common.h"

#include "purrgo/app_fsm.h"
#include "purrgo/gfx_icon.h"
#include "purrgo/gfx_rect.h"
#include "purrgo/gfx_text.h"
#include "purrgo/hardware_config.h"
#include "purrgo/map_controller.h"
#include "purrgo/pgo_text.h"
#include "purrgo/purrgo_format.h"
#include "purrgo/purrgo_poi_icons.h"
#include "purrgo/waypoint.h"

#include <string.h>

#define ICON_CX      7                /* центр иконки 11x11 по X */
#define NAME_X       14
#define NAME_CHARS   17               /* название: не больше 17 символов, длиннее - 15 и ".." */
#define RIGHT_MARGIN 3

purrgo_poi_origin_t purrgo_search_pick_origin(int32_t *lat_1e7, int32_t *lon_1e7)
{
    const purrgo_gnss_solution_t *fix = purrgo_app_get_gnss_solution();

    if (fix != NULL && fix->valid) {
        *lat_1e7 = fix->lat_1e7;
        *lon_1e7 = fix->lon_1e7;
        return PURRGO_POI_ORIGIN_GNSS;
    }
    if (purrgo_app_get_last_position(lat_1e7, lon_1e7)) {
        return PURRGO_POI_ORIGIN_LAST;
    }
    *lat_1e7 = map_app_get_map_center_lat();
    *lon_1e7 = map_app_get_map_center_lon();
    return PURRGO_POI_ORIGIN_MAP;
}

const char *purrgo_search_origin_text(purrgo_poi_origin_t origin)
{
    switch (origin) {
        case PURRGO_POI_ORIGIN_GNSS: return "GNSS";
        case PURRGO_POI_ORIGIN_LAST: return "LAST FIX";
        default:                     return "MAP CENTER";
    }
}

/* Название не длиннее NAME_CHARS символов; пустое - "(no name)". */
static void fit_name(const char *name, char *out, size_t size)
{
    const size_t len = strlen(name);

    if (len == 0u) {
        purrgo_snprintf(out, size, "(no name)");
    } else if (len <= NAME_CHARS) {
        purrgo_snprintf(out, size, "%s", name);
    } else {
        purrgo_snprintf(out, size, "%.*s..", NAME_CHARS - 2, name);
    }
}

void ui_search_draw_row(gfx_context_t *gfx, ui_rows_t *rows, int16_t list_y0, int shown,
                        bool selected, const ui_search_row_t *row)
{
    char name[NAME_CHARS + 8];
    char dist[16];
    char right[24];
    char sig[NAME_CHARS + 8 + 24 + 8];
    const int16_t y = (int16_t)(list_y0 + shown * UI_SEARCH_ROW_H);

    fit_name(row->name, name, sizeof name);
    purrgo_wpt_format_distance(dist, sizeof dist, row->dist_m);
    purrgo_snprintf(right, sizeof right, "%s %s", dist, purrgo_wpt_cardinal(row->azimuth_deg));

    gfx_set_color(gfx, selected ? WHITE : BLACK, selected ? BLACK : WHITE);
    gfx_fill_rect(gfx, 0, y, PURRGO_HW_DISPLAY_WIDTH_PX, UI_SEARCH_ROW_H);

    if (row->glyph == '\0') {
        /* Иконки цветные: на выделенной (чёрной) строке под ней светлая подложка. */
        if (selected) {
            gfx_set_color(gfx, BLACK, WHITE);
            gfx_fill_rect(gfx, 1, y, 13, UI_SEARCH_ROW_H);
        }
        gfx_draw_icon_11x11(gfx, ICON_CX, (int16_t)(y + 6), purrgo_poi_icons[row->type]);
    } else {
        char g[2] = { row->glyph, '\0' };

        gfx_set_color(gfx, selected ? WHITE : BLACK, selected ? BLACK : WHITE);
        gfx_draw_string(gfx, 4, (int16_t)(y + 2), g);
    }

    gfx_set_color(gfx, selected ? WHITE : BLACK, selected ? BLACK : WHITE);
    gfx_draw_string(gfx, NAME_X, (int16_t)(y + 2), name);
    gfx_draw_string(gfx, (int16_t)(PURRGO_HW_DISPLAY_WIDTH_PX - RIGHT_MARGIN - 6 * (int16_t)strlen(right)),
                    (int16_t)(y + 2), right);

    /* Подпись строки для частичного обновления: всё, что видно в строке, плюс выделение. */
    purrgo_snprintf(sig, sizeof sig, "%u|%u|%s|%s", (unsigned)row->layer, (unsigned)row->type,
                    name, right);
    ui_rows_update(rows, shown, selected, sig);
}
