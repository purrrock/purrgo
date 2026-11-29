/*
 * Деградация при отказе узлов (purrgo/hw_health.h, app_fsm.c, docs/fault-handling.md):
 *   - SD: трек закрывается, карта отключается (purrgo_platform_node_disable), сигнал ERROR; запись не
 *     возобновляется до пробы; проба раз в 10 минут; успех пробы - INFO и запись снова идёт;
 *   - GNSS в режиме трекера: возврат на карту, трек закрыт, приёмник отключён;
 *   - дисплей: трекер без дисплея, один кадр "DISPLAY FAULT", дальше перерисовок нет, дисплей отключён,
 *     K1 + K4 выключает прибор;
 *   - SD и GNSS мертвы: полный останов (кнопки не действуют, всё выключено, нет запросов на перерисовку),
 *     проба GNSS возвращает работу;
 *   - SOUND = OFF: отказы молчат;
 *   - пункты меню BOOKS и TRACKER не работают без нужных узлов.
 */
#include <stdlib.h>
#include <string.h>
#include "purrgo/app_fsm.h"
#include "purrgo/app_ui.h"
#include "purrgo/config.h"
#include "purrgo/gnss_receiver.h"
#include "purrgo/gnss_duty.h"
#include "purrgo/hw_fault.h"
#include "purrgo/hw_health.h"
#include "purrgo/menu_controller.h"
#include "purrgo/track_logger.h"
#include "purrgo/hardware_config.h"
#include "purrgo/ui/ui_dirty.h"
#include "fake_fs.h"
#include "fake_power.h"
#include "test_common.h"

static uint32_t g_now;
uint32_t purrgo_system_time_ms(void) { return g_now; }

#define W 176
#define H 264
static uint8_t g_fb[W * H];
static void cb_draw(void *fb, int16_t x, int16_t y, gfx_color_t c)
{
    (void)fb;
    if (x >= 0 && x < W && y >= 0 && y < H) { g_fb[y * W + x] = (uint8_t)(c + 1); }
}
static gfx_color_t cb_read(void *fb, int16_t x, int16_t y)
{
    (void)fb;
    return (x >= 0 && x < W && y >= 0 && y < H) ? (gfx_color_t)(g_fb[y * W + x] - 1) : 0;
}
static gfx_context_t g_gfx;

static void feed(const char *body)
{
    char line[160];
    unsigned cs = 0;
    for (const char *p = body; *p; p++) { cs ^= (unsigned char)*p; }
    snprintf(line, sizeof line, "$%s*%02X", body, cs);
    for (size_t i = 0; line[i]; i++) { purrgo_app_feed_gnss_byte((uint8_t)line[i]); }
    purrgo_app_feed_gnss_byte('\r');
    purrgo_app_feed_gnss_byte('\n');
}

static void feed_epoch(int minute, int step)
{
    char rmc[160], gga[160];
    const int lat_min_1e5 = 3354000 + step * 8000;
    snprintf(rmc, sizeof rmc,
             "GPRMC,09%02d15.00,A,31%02d.%05d,N,03528.39000,E,0.50,90.00,191026,,,A",
             minute, lat_min_1e5 / 100000, lat_min_1e5 % 100000);
    snprintf(gga, sizeof gga,
             "GPGGA,09%02d15.00,31%02d.%05d,N,03528.39000,E,1,08,1.1,100.0,M,18.9,M,,",
             minute, lat_min_1e5 / 100000, lat_min_1e5 % 100000);
    feed(rmc);
    feed(gga);
}

static void run_ticks(uint32_t ms)
{
    for (uint32_t t = 0; t < ms; t += 100) { g_now += 100; purrgo_app_tick(g_now); }
}

/* Эпоха GNSS и секунда времени: приёмник "живой". */
static void gnss_alive(int step)
{
    /* Время GNSS идёт вместе с часами прибора: иначе фильтр времени отвергнет "прыжки" назад. */
    feed_epoch(20 + (int)((g_now / 60000U) % 39U), step);
    run_ticks(1000);
}

static void setup(purrgo_sound_level_t level)
{
    fake_fs_reset();
    fake_power_reset();
    purrgo_hw_fault_reset();
    memset(&app_config, 0, sizeof app_config);
    g_now = 200000;
    purrgo_logger_reset();
    purrgo_app_ui_reset();
    purrgo_app_init();
    app_config.log_mode = LOGGER_MODE_STANDARD;
    app_config.sound_level = level;
    app_config.last_lat_1e7 = 315590000;
    app_config.last_lon_1e7 = 354731666;
    purrgo_logger_set_mode(app_config.log_mode);
    CHECK(gfx_init(&g_gfx, W, H, g_fb, cb_draw, cb_read));
    run_ticks(1000);
    gnss_alive(0);
    gnss_alive(1);
    CHECK(purrgo_app_get_gnss_solution()->valid);
    purrgo_app_ui_render(&g_gfx, purrgo_app_get_gnss_solution(), NULL);
}

/* Сообщения SD о сбое монтирования раз в 10 с, как делает драйвер. */
static void sd_failing_for(uint32_t ms)
{
    for (uint32_t t = 0; t < ms; t += 10000) {
        purrgo_hw_fault(PURRGO_HWF_SD, "mount error 13");
        run_ticks(10000);
    }
}

static void kill_sd(void) { sd_failing_for(50000); }

static void kill_gnss(void)
{
    purrgo_hw_fault(PURRGO_HWF_GNSS, "module sends no data");
    run_ticks(130000);
}

static void kill_display(void)
{
    for (int i = 0; i < 4; i++) {
        purrgo_hw_fault(PURRGO_HWF_DISPLAY, "op failed");
        run_ticks(2000);
    }
}

static void cb_sd_ok(purrgo_hw_t hw)
{
    if (hw == PURRGO_HWF_SD) { purrgo_hw_fault_clear(PURRGO_HWF_SD); }
}
static void cb_gnss_ok(purrgo_hw_t hw)
{
    if (hw == PURRGO_HWF_GNSS) { purrgo_hw_fault_clear(PURRGO_HWF_GNSS); }
}

static int count_px(uint8_t v)
{
    int n = 0;
    for (int i = 0; i < W * H; i++) if (g_fb[i] == v) n++;
    return n;
}

static void test_sd_dead_and_recovery(void)
{
    setup(PURRGO_SOUND_LEVEL_HIGH);
    CHECK(purrgo_logger_get_state() == LOGGER_STATE_RECORDING);
    fake_sound_reset();

    kill_sd();
    CHECK(purrgo_hw_dead(PURRGO_HWF_SD));
    CHECK(fake_node_disable_calls(PURRGO_HWF_SD) == 1);
    CHECK(fake_node_disable_calls(PURRGO_HWF_GNSS) == 0);
    CHECK(purrgo_logger_get_state() != LOGGER_STATE_RECORDING);
    CHECK(fake_sound_count(PURRGO_SOUND_ERROR) == 2);   /* эпизод сбоя и признание узла неисправным */
    /* Путевой компьютер и карта без SD остаются на экране. */
    CHECK(purrgo_app_get_state() == APP_STATE_MAP);

    /* Запись не возобновляется, пока SD мертва. */
    for (int i = 0; i < 5; i++) { gnss_alive(2 + i); }
    CHECK(purrgo_logger_get_state() != LOGGER_STATE_RECORDING);
    CHECK(fake_node_probe_calls(PURRGO_HWF_SD) == 0);

    /* Через 10 минут проба; она неудачна - снова отключена, без звука. */
    fake_sound_reset();
    fake_node_set_probe_result(true);
    run_ticks(PURRGO_HW_RECOVER_PERIOD_MS);
    CHECK(fake_node_probe_calls(PURRGO_HWF_SD) == 1);
    purrgo_hw_fault(PURRGO_HWF_SD, "mount error 13");   /* карта по-прежнему не монтируется */
    run_ticks(1000);
    CHECK(purrgo_hw_dead(PURRGO_HWF_SD));
    CHECK(fake_node_disable_calls(PURRGO_HWF_SD) == 2);
    CHECK(fake_sound_count(PURRGO_SOUND_ERROR) == 0);

    /* Следующая проба удачна: INFO, запись возобновляется новым треком. */
    fake_node_set_probe_cb(cb_sd_ok);
    run_ticks(PURRGO_HW_RECOVER_PERIOD_MS);
    CHECK(fake_node_probe_calls(PURRGO_HWF_SD) == 2);
    run_ticks(1000);
    CHECK(!purrgo_hw_dead(PURRGO_HWF_SD));
    CHECK(fake_sound_count(PURRGO_SOUND_INFO) >= 1);
    gnss_alive(10);
    gnss_alive(11);
    CHECK(purrgo_logger_get_state() == LOGGER_STATE_RECORDING);
}

static void test_sound_off_is_silent(void)
{
    setup(PURRGO_SOUND_LEVEL_OFF);
    kill_sd();
    CHECK(purrgo_hw_dead(PURRGO_HWF_SD));
    CHECK(fake_node_disable_calls(PURRGO_HWF_SD) == 1);   /* отключение идёт, звука нет */
    CHECK(fake_sound_total() == 0);
}

static void to_tracker(void)
{
    char text[64];
    purrgo_app_handle_button(PURRGO_BTN_KEY4_LONG);
    purrgo_app_handle_button(PURRGO_BTN_KEY4_SHORT);
    CHECK(purrgo_app_get_state() == APP_STATE_MENU_MAIN);
    menu_app_get_main_item_text(2, text, sizeof text);
    CHECK(strncmp(text, "TRACKER", 7) == 0);
    for (int i = 0; i < 2; i++) { purrgo_app_handle_button(PURRGO_BTN_KEY2_SHORT); }
    purrgo_app_handle_button(PURRGO_BTN_KEY3_SHORT);
}

static void test_gnss_dead_in_tracker(void)
{
    setup(PURRGO_SOUND_LEVEL_HIGH);
    to_tracker();
    CHECK(purrgo_app_get_state() == APP_STATE_TRACKER_SCREEN_OFF);
    purrgo_app_ui_render(&g_gfx, purrgo_app_get_gnss_solution(), NULL);

    kill_gnss();
    CHECK(purrgo_hw_dead(PURRGO_HWF_GNSS));
    CHECK(fake_node_disable_calls(PURRGO_HWF_GNSS) == 1);
    /* Трекеру без приёмника делать нечего: прибор вернулся на карту (дисплей работает). */
    CHECK(purrgo_app_get_state() == APP_STATE_MAP);
    CHECK(!purrgo_app_tracker_mode_active());
    CHECK(purrgo_logger_get_state() != LOGGER_STATE_RECORDING);
    CHECK(purrgo_app_ui_needs_render(g_now));

    /* Пункт TRACKER в меню не срабатывает, пока GNSS мертв. */
    to_tracker();
    CHECK(purrgo_app_get_state() == APP_STATE_MENU_MAIN);

    /* Проба GNSS удалась: приёмник снова работает. */
    fake_node_set_probe_cb(cb_gnss_ok);
    run_ticks(PURRGO_HW_RECOVER_PERIOD_MS);
    run_ticks(2000);
    CHECK(fake_node_probe_calls(PURRGO_HWF_GNSS) == 1);
    CHECK(!purrgo_hw_dead(PURRGO_HWF_GNSS));
}

static void test_books_blocked_without_sd(void)
{
    char text[64];
    int books = -1;

    setup(PURRGO_SOUND_LEVEL_HIGH);
    kill_sd();
    purrgo_app_handle_button(PURRGO_BTN_KEY4_LONG);
    purrgo_app_handle_button(PURRGO_BTN_KEY4_SHORT);
    CHECK(purrgo_app_get_state() == APP_STATE_MENU_MAIN);
    for (int i = 0; i < 20; i++) {
        menu_app_get_main_item_text(i, text, sizeof text);
        if (strncmp(text, "BOOKS", 5) == 0) { books = i; break; }
    }
    CHECK(books >= 0);
    for (int i = 0; i < books; i++) { purrgo_app_handle_button(PURRGO_BTN_KEY2_SHORT); }
    CHECK(menu_app_get_main_cursor() == books);
    purrgo_app_handle_button(PURRGO_BTN_KEY3_SHORT);
    CHECK(purrgo_app_get_state() == APP_STATE_MENU_MAIN);   /* читалка не открылась */
}

static void test_display_dead_headless_tracker(void)
{
    setup(PURRGO_SOUND_LEVEL_HIGH);
    CHECK(purrgo_logger_get_state() == LOGGER_STATE_RECORDING);

    kill_display();
    CHECK(purrgo_hw_dead(PURRGO_HWF_DISPLAY));
    CHECK(fake_node_disable_calls(PURRGO_HWF_DISPLAY) == 1);
    CHECK(purrgo_app_get_state() == APP_STATE_TRACKER_SCREEN_OFF);
    CHECK(purrgo_app_tracker_mode_active());

    /* Один кадр с причиной (последняя попытка показать текст), дальше перерисовок нет. */
    CHECK(purrgo_app_ui_needs_render(g_now));
    memset(g_fb, 0, sizeof g_fb);
    purrgo_app_ui_render(&g_gfx, purrgo_app_get_gnss_solution(), NULL);
    CHECK(count_px(BLACK + 1) > 500);
    CHECK(count_px(WHITE + 1) > 500);
    CHECK(!purrgo_app_ui_needs_render(g_now));
    for (int i = 0; i < 5; i++) { gnss_alive(2 + i); CHECK(!purrgo_app_ui_needs_render(g_now)); }
    CHECK(purrgo_app_deep_sleep_allowed(g_now));

    /* Запись трека идёт. */
    CHECK(purrgo_logger_get_state() == LOGGER_STATE_RECORDING);

    /* Обычные кнопки игнорируются, K1 + K4 выключает прибор (на карту возвращаться некуда). */
    purrgo_app_handle_button(PURRGO_BTN_KEY3_SHORT);
    CHECK(purrgo_app_get_state() == APP_STATE_TRACKER_SCREEN_OFF);
    CHECK(fake_power_off_calls() == 0);
    purrgo_app_handle_button(PURRGO_BTN_COMBO_K1_K4);
    CHECK(fake_power_off_calls() == 1);
}

static void test_halt_and_return(void)
{
    setup(PURRGO_SOUND_LEVEL_HIGH);
    kill_sd();
    CHECK(purrgo_app_get_state() == APP_STATE_MAP);   /* GNSS и дисплей живы: навигация работает */
    fake_sound_reset();
    kill_gnss();                                       /* GNSS тоже: режимов не осталось */
    CHECK(!purrgo_hw_any_mode_available());
    CHECK(purrgo_app_get_state() == APP_STATE_FAULT_HALT);
    CHECK(fake_power_gnss_off_calls() >= 1);
    CHECK(fake_power_unmount_calls() >= 1);
    CHECK(fake_sound_count(PURRGO_SOUND_ERROR) >= 1);

    /* Кадр с причиной: один; потом экран не просит перерисовок и прибор может уйти в сон. */
    CHECK(purrgo_app_ui_needs_render(g_now));
    memset(g_fb, 0, sizeof g_fb);
    purrgo_app_ui_render(&g_gfx, purrgo_app_get_gnss_solution(), NULL);
    CHECK(count_px(BLACK + 1) > 500);
    CHECK(!purrgo_app_ui_needs_render(g_now));
    run_ticks(30000);
    CHECK(!purrgo_app_ui_needs_render(g_now));
    CHECK(purrgo_app_deep_sleep_allowed(g_now));

    /* Кнопки не действуют. */
    purrgo_app_handle_button(PURRGO_BTN_KEY4_LONG);
    purrgo_app_handle_button(PURRGO_BTN_KEY3_SHORT);
    purrgo_app_handle_button(PURRGO_BTN_COMBO_K1_K4);
    CHECK(purrgo_app_get_state() == APP_STATE_FAULT_HALT);
    CHECK(fake_power_off_calls() == 0);

    /* Проба GNSS удалась: навигация снова возможна, прибор уходит с экрана останова на карту. */
    fake_node_set_probe_cb(cb_gnss_ok);
    run_ticks(PURRGO_HW_RECOVER_PERIOD_MS);
    run_ticks(2000);
    CHECK(fake_node_probe_calls(PURRGO_HWF_GNSS) >= 1);
    CHECK(purrgo_app_get_state() == APP_STATE_MAP);
    CHECK(purrgo_app_ui_needs_render(g_now));
    CHECK(purrgo_hw_dead(PURRGO_HWF_SD));
}

static void test_display_and_gnss_dead_halts(void)
{
    setup(PURRGO_SOUND_LEVEL_HIGH);
    kill_display();
    CHECK(purrgo_app_get_state() == APP_STATE_TRACKER_SCREEN_OFF);
    purrgo_app_ui_render(&g_gfx, purrgo_app_get_gnss_solution(), NULL);
    kill_gnss();
    CHECK(purrgo_app_get_state() == APP_STATE_FAULT_HALT);
    CHECK(purrgo_app_ui_needs_render(g_now));     /* последняя попытка показать причину */
    purrgo_app_ui_render(&g_gfx, purrgo_app_get_gnss_solution(), NULL);
    CHECK(!purrgo_app_ui_needs_render(g_now));
    CHECK(purrgo_app_deep_sleep_allowed(g_now));

    /* GNSS вернулся: трекер без дисплея (SD жива). */
    fake_node_set_probe_cb(cb_gnss_ok);
    run_ticks(PURRGO_HW_RECOVER_PERIOD_MS);
    run_ticks(2000);
    CHECK(purrgo_app_get_state() == APP_STATE_TRACKER_SCREEN_OFF);
    CHECK(purrgo_app_tracker_mode_active());
}

int main(void)
{
    test_sd_dead_and_recovery();
    test_sound_off_is_silent();
    test_gnss_dead_in_tracker();
    test_books_blocked_without_sd();
    test_display_dead_headless_tracker();
    test_halt_and_return();
    test_display_and_gnss_dead_halts();
    return test_finish("test_degraded_mode");
}
