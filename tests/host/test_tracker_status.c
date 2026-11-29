/*
 * Экран режима трекера: статус записи и GNSS, итоги трека.
 *   - purrgo_tracker_rec_status(): приоритет сбоев (питание, нет места, ошибка SD, запись выключена, ждём фикс);
 *   - purrgo_tracker_gnss_status() и purrgo_tracker_status_ok();
 *   - purrgo_logger_get_stats(): число точек, длина трека по хордам, время последней точки по часовому поясу,
 *     "SD FULL" отличается от обычной ошибки записи, новый файл обнуляет итоги, остановка логгера - нет.
 */
#include <stdio.h>
#include <string.h>
#include "purrgo/config.h"
#include "purrgo/geo.h"
#include "purrgo/purrgo_time.h"
#include "purrgo/track_logger.h"
#include "purrgo/tracker_status.h"
#include "fake_fs.h"
#include "fake_power.h"
#include "test_common.h"

uint32_t purrgo_system_time_ms(void) { return 0; }

#define LAT0 537135000
#define LON0 284199000

/* Точка через n секунд от начала (10:00:00 UTC, 25.11.2026); шаг ~33 м при n кратном 15, зигзаг по долготе. */
static purrgo_gnss_solution_t pt(uint32_t n)
{
    purrgo_gnss_solution_t f;
    memset(&f, 0, sizeof f);
    f.valid = true; f.time_valid = true; f.fix_type = 3; f.fix_quality = 1;
    f.satellites_tracked = 9; f.hdop_100 = 100;
    f.year = 26; f.month = 11; f.day = 25;
    f.hours = (uint8_t)(10U + n / 3600U); f.minutes = (uint8_t)((n / 60U) % 60U); f.seconds = (uint8_t)(n % 60U);
    f.lat_1e7 = LAT0 + (int32_t)(n * 200U);
    f.lon_1e7 = LON0 + (int32_t)((n % 2U) * 3000U);
    f.alt_m = 100;
    f.speed_knots = 500;
    return f;
}

static void start_session(void)
{
    fake_fs_reset();
    fake_fs_idle_hint_reset();
    fake_power_reset();
    purrgo_logger_reset();
    memset(&app_config, 0, sizeof app_config);
    purrgo_logger_set_mode(LOGGER_MODE_EXPEDITION);
    const purrgo_gnss_solution_t first = pt(0);
    CHECK(purrgo_logger_start(&first));
}

static purrgo_tracker_status_in_t ok_in(void)
{
    purrgo_tracker_status_in_t in;
    memset(&in, 0, sizeof in);
    in.logger_mode = LOGGER_MODE_EXPEDITION;
    in.logger_state = LOGGER_STATE_RECORDING;
    in.gnss_fix = true;
    return in;
}

static void test_status_priority(void)
{
    purrgo_tracker_status_in_t in = ok_in();

    CHECK(purrgo_tracker_rec_status(&in) == PURRGO_TRACKER_REC_RECORDING);
    CHECK(purrgo_tracker_gnss_status(&in) == PURRGO_TRACKER_GNSS_OK);
    CHECK(purrgo_tracker_status_ok(&in));

    in.logger_state = LOGGER_STATE_IDLE;            /* ещё нет первого фикса */
    CHECK(purrgo_tracker_rec_status(&in) == PURRGO_TRACKER_REC_WAIT_FIX);
    CHECK(purrgo_tracker_status_ok(&in));

    in.logger_mode = LOGGER_MODE_OFF;               /* запись выключена в настройках */
    CHECK(purrgo_tracker_rec_status(&in) == PURRGO_TRACKER_REC_OFF);
    CHECK(!purrgo_tracker_status_ok(&in));

    in = ok_in();
    in.logger_state = LOGGER_STATE_ERROR;
    CHECK(purrgo_tracker_rec_status(&in) == PURRGO_TRACKER_REC_SD_ERROR);
    CHECK(!purrgo_tracker_status_ok(&in));

    in = ok_in();
    in.sd_fault = true;                             /* карта в сбое, логгер ещё не заметил */
    CHECK(purrgo_tracker_rec_status(&in) == PURRGO_TRACKER_REC_SD_ERROR);

    in.logger_state = LOGGER_STATE_ERROR;
    in.storage_full = true;                         /* нет места важнее общей ошибки */
    CHECK(purrgo_tracker_rec_status(&in) == PURRGO_TRACKER_REC_SD_FULL);

    in.supply_blocked = true;                       /* низкое питание важнее всего */
    CHECK(purrgo_tracker_rec_status(&in) == PURRGO_TRACKER_REC_LOW_POWER);
    CHECK(!purrgo_tracker_status_ok(&in));
}

static void test_gnss_status(void)
{
    purrgo_tracker_status_in_t in = ok_in();

    in.gnss_fix = false;
    CHECK(purrgo_tracker_gnss_status(&in) == PURRGO_TRACKER_GNSS_NO_FIX);
    CHECK(purrgo_tracker_status_ok(&in));           /* нет фикса - не неисправность, а плохое небо */

    in.gnss_fault = true;
    in.gnss_fix = true;                             /* сбой важнее решения, оставшегося от прошлого включения */
    CHECK(purrgo_tracker_gnss_status(&in) == PURRGO_TRACKER_GNSS_FAULT);
    CHECK(!purrgo_tracker_status_ok(&in));

    /* Тексты помещаются в строку экрана: подпись 8 символов + значение до 21 (29 символов в строке). */
    for (int i = 0; i <= (int)PURRGO_TRACKER_REC_LOW_POWER; i++) {
        const char *t = purrgo_tracker_rec_text((purrgo_tracker_rec_t)i);
        CHECK(strlen(t) > 0 && strlen(t) <= 18);
    }
    for (int i = 0; i <= (int)PURRGO_TRACKER_GNSS_FAULT; i++) {
        CHECK(strlen(purrgo_tracker_gnss_text((purrgo_tracker_gnss_t)i)) > 0);
    }
}

static void test_stats_points_distance_time(void)
{
    purrgo_logger_stats_t st;

    start_session();
    purrgo_logger_get_stats(&st);
    CHECK(st.points == 0 && st.distance_m == 0 && !st.last_valid && !st.storage_full);

    uint32_t expect_m = 0;
    purrgo_gnss_solution_t prev = pt(0);
    int added = 0;
    for (uint32_t n = 15; n <= 15U * 6U; n += 15U) {
        const purrgo_gnss_solution_t f = pt(n);
        if (purrgo_logger_add_point(&f)) {
            added++;
            if (added > 1) {                        /* первая точка - опорная, отрезка до неё нет */
                expect_m += purrgo_geo_distance_m(prev.lat_1e7, prev.lon_1e7, f.lat_1e7, f.lon_1e7);
            }
            prev = f;
        }
    }
    CHECK(added >= 4);
    purrgo_logger_get_stats(&st);
    CHECK(st.points == (uint32_t)added);
    CHECK(st.distance_m == expect_m);
    CHECK(st.distance_m > 50U);
    CHECK(st.last_valid);
    CHECK(st.last_day == 25 && st.last_month == 11);
    CHECK(st.last_hours == 10 && st.last_minutes == 1);   /* последняя точка: n = 90 с, часовой пояс 0 */

    /* Часовой пояс пользователя применяется к времени точки. */
    app_config.tz_offset_minutes = 180;
    const purrgo_gnss_solution_t late = pt(15U * 7U);
    CHECK(purrgo_logger_add_point(&late));
    purrgo_logger_get_stats(&st);
    CHECK(st.last_hours == 13 && st.last_minutes == 1);
    app_config.tz_offset_minutes = 0;

    /* Остановка логгера итоги не сбрасывает (экран трекера показывает их и после выхода). */
    const uint32_t points = st.points;
    purrgo_logger_stop();
    purrgo_logger_get_stats(&st);
    CHECK(st.points == points && st.last_valid);

    /* Новый файл - новые итоги. */
    const purrgo_gnss_solution_t again = pt(1000);
    CHECK(purrgo_logger_start(&again));
    purrgo_logger_get_stats(&st);
    CHECK(st.points == 0 && st.distance_m == 0 && !st.last_valid);
    purrgo_logger_stop();
}

static void test_stats_storage_full(void)
{
    purrgo_logger_stats_t st;

    /* Обычная ошибка записи: ERROR, но не "нет места". */
    start_session();
    g_fault.fail_write = 1;
    int errored = 0;
    for (uint32_t n = 15; n <= 15U * 40U && !errored; n += 15U) {
        const purrgo_gnss_solution_t f = pt(n);
        (void)purrgo_logger_add_point(&f);
        errored = (purrgo_logger_get_state() == LOGGER_STATE_ERROR);
    }
    CHECK(errored);
    purrgo_logger_get_stats(&st);
    CHECK(!st.storage_full);
    CHECK(st.points >= 1);                          /* точки, принятые до сбоя, учтены */
    purrgo_logger_reset();

    /* Короткая запись из-за нехватки места: тот же ERROR, но с признаком "SD FULL". */
    start_session();
    g_fault.fail_write = 1;
    g_fault.no_space = 1;
    errored = 0;
    for (uint32_t n = 15; n <= 15U * 40U && !errored; n += 15U) {
        const purrgo_gnss_solution_t f = pt(n);
        (void)purrgo_logger_add_point(&f);
        errored = (purrgo_logger_get_state() == LOGGER_STATE_ERROR);
    }
    CHECK(errored);
    purrgo_logger_get_stats(&st);
    CHECK(st.storage_full);

    /* Место появилось (карту очистили), запись возобновилась и сброс прошёл: признак снят. */
    g_fault.fail_write = 0;
    g_fault.no_space = 0;
    const purrgo_gnss_solution_t f = pt(15U * 41U);
    CHECK(purrgo_logger_start(&f));
    purrgo_logger_get_stats(&st);
    CHECK(!st.storage_full);                        /* состояние RECORDING: не ERROR */
    purrgo_logger_stop();
}

int main(void)
{
    test_status_priority();
    test_gnss_status();
    test_stats_points_distance_time();
    test_stats_storage_full();
    return test_finish("test_tracker_status");
}
