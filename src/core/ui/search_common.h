#ifndef PURRGO_SEARCH_COMMON_H
#define PURRGO_SEARCH_COMMON_H

/*
 * Общее для двух поисков: простого (SEARCH: menu_poi.c, ui_poi_results.c) и умного
 * (search_screen.c, ui_search.c) - начало отсчёта и строка списка результатов.
 */

#include <stdbool.h>
#include <stdint.h>

#include "purrgo/gfx_renderer.h"
#include "purrgo/poi_search.h"
#include "ui_rows.h"

/*
 * Начало отсчёта: фикс GNSS, иначе последняя известная позиция, иначе центр вида карты.
 * Возвращает источник (для подписи на экране), координаты - в 1e-7 градуса.
 */
purrgo_poi_origin_t purrgo_search_pick_origin(int32_t *lat_1e7, int32_t *lon_1e7);

/* Подпись источника: "GNSS", "LAST FIX", "MAP CENTER". */
const char *purrgo_search_origin_text(purrgo_poi_origin_t origin);

/* Высота строки списка результатов, px. */
#define UI_SEARCH_ROW_H 12

/* Строка списка результатов: значок, название, расстояние и румб. */
typedef struct {
    const char *name;        /* PurrGO-256, как хранится в .db: перекодировать нельзя */
    uint32_t    dist_m;
    uint16_t    azimuth_deg;
    uint8_t     layer;       /* только в подпись строки (частичное обновление) */
    uint8_t     type;        /* код Type: иконка POI из purrgo_poi_icons */
    char        glyph;       /* 0 - иконка POI по type, иначе символ слоя в колонке иконки */
} ui_search_row_t;

/*
 * Рисует строку номер shown списка, начатого с y = list_y0, и регистрирует её в rows для
 * частичного обновления (ui_rows_update). Пустое название выводится как "(no name)",
 * длиннее 17 символов - 15 и "..".
 */
void ui_search_draw_row(gfx_context_t *gfx, ui_rows_t *rows, int16_t list_y0, int shown,
                        bool selected, const ui_search_row_t *row);

#endif /* PURRGO_SEARCH_COMMON_H */
