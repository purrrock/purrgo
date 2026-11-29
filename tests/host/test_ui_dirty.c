/*
 * Очередь перерисовки по данным (ui_dirty.c): интервал между перерисовками, остаток до следующей возможной
 * перерисовки (его платформа сообщает дисплею как паузу до следующего обновления) и смена интервала по экрану.
 */
#include "purrgo/ui/ui_dirty.h"
#include "test_common.h"

int main(void)
{
    purrgo_ui_dirty_throttle_reset(1000u);
    purrgo_ui_dirty_clear(UI_DIRTY_SCREEN | UI_DIRTY_MAP | UI_DIRTY_STATUS | UI_DIRTY_TRACK);

    /* Интервал по умолчанию: данные не чаще PURRGO_UI_MIN_DATA_REDRAW_MS. */
    purrgo_ui_dirty_defer();
    purrgo_ui_dirty_tick(1000u + PURRGO_UI_MIN_DATA_REDRAW_MS - 1u);
    CHECK(!purrgo_ui_dirty_test(UI_DIRTY_SCREEN));
    purrgo_ui_dirty_tick(1000u + PURRGO_UI_MIN_DATA_REDRAW_MS);
    CHECK(purrgo_ui_dirty_test(UI_DIRTY_SCREEN));

    /* Остаток до следующей возможной перерисовки по данным: отсчёт от последней перерисовки. */
    purrgo_ui_dirty_clear(UI_DIRTY_SCREEN);
    const uint32_t t0 = 1000u + PURRGO_UI_MIN_DATA_REDRAW_MS;      /* момент последней перерисовки */
    CHECK(purrgo_ui_dirty_data_wait_ms(t0) == PURRGO_UI_MIN_DATA_REDRAW_MS);
    CHECK(purrgo_ui_dirty_data_wait_ms(t0 + 1200u) == PURRGO_UI_MIN_DATA_REDRAW_MS - 1200u);
    CHECK(purrgo_ui_dirty_data_wait_ms(t0 + PURRGO_UI_MIN_DATA_REDRAW_MS) == 0u);
    CHECK(purrgo_ui_dirty_data_wait_ms(t0 + 10u * PURRGO_UI_MIN_DATA_REDRAW_MS) == 0u);

    /* Карта: длиннее интервал, перерисовка раньше не созревает. */
    purrgo_ui_dirty_set_interval(PURRGO_UI_MIN_MAP_REDRAW_MS);
    CHECK(PURRGO_UI_MIN_MAP_REDRAW_MS > PURRGO_UI_MIN_DATA_REDRAW_MS);
    purrgo_ui_dirty_throttle_reset(0u);
    purrgo_ui_dirty_defer();
    purrgo_ui_dirty_tick(PURRGO_UI_MIN_DATA_REDRAW_MS);
    CHECK(!purrgo_ui_dirty_test(UI_DIRTY_SCREEN));
    CHECK(purrgo_ui_dirty_data_wait_ms(PURRGO_UI_MIN_DATA_REDRAW_MS) ==
          PURRGO_UI_MIN_MAP_REDRAW_MS - PURRGO_UI_MIN_DATA_REDRAW_MS);
    purrgo_ui_dirty_tick(PURRGO_UI_MIN_MAP_REDRAW_MS);
    CHECK(purrgo_ui_dirty_test(UI_DIRTY_SCREEN));

    /* Важное событие выводится сразу и начинает новый интервал. */
    purrgo_ui_dirty_clear(UI_DIRTY_SCREEN);
    purrgo_ui_dirty_now(50000u);
    CHECK(purrgo_ui_dirty_test(UI_DIRTY_SCREEN));
    CHECK(purrgo_ui_dirty_data_wait_ms(50000u) == PURRGO_UI_MIN_MAP_REDRAW_MS);

    return test_finish("test_ui_dirty");
}
