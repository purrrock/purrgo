/*
 * Host-тесты фильтра "незначительных изменений" в track_logger: точка пишется,
 * только если трек в этом месте заметно изменился (отклонение от продолжения
 * последнего отрезка, разворот, предельная хорда) или по таймауту.
 * Геометрия задаётся в метрах от опорной точки, чтобы тесты не зависели от
 * внутренних единиц (1e-7 градуса).
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "purrgo/geo.h"
#include "purrgo/track_logger.h"
#include "purrgo/config.h"
#include "fake_fs.h"
#include "test_common.h"

static uint32_t g_now;
uint32_t purrgo_system_time_ms(void) { return g_now; }

#define LAT0 537000000
#define LON0 284000000

/* Фикс через t секунд от 00:00:00 UTC (t < 86400), смещение в метрах на север и восток. */
static purrgo_gnss_solution_t mk(uint32_t t, int north_m, int east_m)
{
    purrgo_gnss_solution_t f;
    memset(&f, 0, sizeof f);
    f.valid = true; f.year = 26; f.month = 10; f.day = 19;
    f.hours = (uint8_t)(t / 3600U); f.minutes = (uint8_t)((t / 60U) % 60U); f.seconds = (uint8_t)(t % 60U);
    const int32_t cos10k = purrgo_geo_cos_10k(LAT0);
    f.lat_1e7 = LAT0 + north_m * PURRGO_1E7_PER_METER;
    f.lon_1e7 = LON0 + (int32_t)((int64_t)east_m * PURRGO_1E7_PER_METER * 10000 / cos10k);
    f.alt_m = 100;
    f.speed_knots = 500;                 /* 5 уз: движемся */
    return f;
}

static void begin(track_logger_mode_t mode)
{
    purrgo_logger_reset();
    fake_fs_reset();
    app_config.tz_offset_minutes = 0;
    purrgo_logger_set_mode(mode);
    purrgo_gnss_solution_t f = mk(0, 0, 0);
    CHECK(purrgo_logger_start(&f));
    CHECK(purrgo_logger_add_point(&f));  /* первая точка пишется всегда */
}

static bool add(uint32_t t, int north_m, int east_m)
{
    purrgo_gnss_solution_t f = mk(t, north_m, east_m);
    return purrgo_logger_add_point(&f);
}

/* Движение на север шагом 10 м за секунду, k = from..to; возвращает число записанных точек. */
static int walk_north(int from, int to)
{
    int n = 0;
    for (int k = from; k <= to; k++) {
        if (add((uint32_t)k, k * 10, 0)) { n++; }
    }
    return n;
}

static void test_straight_line_is_thinned(void)
{
    begin(LOGGER_MODE_STANDARD);
    int n = 1 + walk_north(1, 100);                 /* 1 км по прямой */
    /*
     * Раньше писалась каждая точка (100 штук). Теперь: первая, вторая (направление
     * ещё неизвестно) и по одной на каждые 250 м предельной хорды.
     */
    CHECK(n >= 4 && n <= 6);
    CHECK((size_t)n == purrgo_logger_get_track_point_count());

    /* Все записанные точки лежат на одной линии. */
    track_point_t p;
    for (size_t i = 0; i < purrgo_logger_get_track_point_count(); i++) {
        CHECK(purrgo_logger_get_track_point(i, &p) && p.lon_1e7 == mk(0, 0, 0).lon_1e7);
    }
    purrgo_logger_stop();
}

static void test_speed_change_is_not_a_change(void)
{
    /* Разгон и торможение по прямой - не повод для точки: меняется шаг, а не геометрия. */
    begin(LOGGER_MODE_STANDARD);
    int n = 0;
    int north = 0;
    n += add(1, north += 6, 0);                     /* направление ещё неизвестно: пишется */
    for (int t = 2; t <= 20; t++) {
        north += (t < 10) ? t : (20 - t);           /* шаг растёт и падает, курс прежний */
        n += add((uint32_t)t, north, 0);
    }
    CHECK(n <= 2);
    purrgo_logger_stop();
}

static void test_corner_is_recorded(void)
{
    begin(LOGGER_MODE_STANDARD);
    walk_north(1, 10);                              /* 100 м на север */
    size_t before = purrgo_logger_get_track_point_count();

    CHECK(add(11, 100, 10));                        /* первый шаг после поворота на восток: отклонение 10 м >= 5 м */
    CHECK(purrgo_logger_get_track_point_count() == before + 1);
    /*
     * Хорда последнего отрезка (от последней точки до первой за поворотом) ещё
     * идёт почти на север, поэтому следующая точка тоже заметна и пишется; после
     * неё направление - на восток, и дальше прямо на восток точек нет.
     */
    CHECK(add(12, 100, 20));
    CHECK(!add(13, 100, 30));
    CHECK(!add(14, 100, 40));
    purrgo_logger_stop();
}

static void test_small_deviation_is_ignored(void)
{
    begin(LOGGER_MODE_STANDARD);
    walk_north(1, 5);
    /* Шум приёмника в пределах допуска (3 м вбок) трек не меняет. */
    CHECK(!add(6, 60, 3));
    CHECK(!add(7, 70, -3));
    /* А 6 м вбок - уже заметно. */
    CHECK(add(8, 80, 6));
    purrgo_logger_stop();
}

static void test_there_and_back_keeps_turnaround(void)
{
    /*
     * Прогулка к смотровой и обратно по той же тропе: поперечного отклонения нет,
     * но точка разворота обязана остаться в треке (с точностью до допуска).
     */
    begin(LOGGER_MODE_STANDARD);
    walk_north(1, 20);                              /* 200 м вперёд */
    int turned = 0;
    for (int k = 19; k >= 0; k--) {                 /* и обратно к старту */
        turned += add((uint32_t)(21 + (19 - k)), k * 10, 0);
    }
    CHECK(turned >= 1);

    int32_t max_lat = LAT0;
    track_point_t p;
    for (size_t i = 0; i < purrgo_logger_get_track_point_count(); i++) {
        CHECK(purrgo_logger_get_track_point(i, &p));
        if (p.lat_1e7 > max_lat) { max_lat = p.lat_1e7; }
    }
    CHECK(max_lat >= LAT0 + 190 * PURRGO_1E7_PER_METER);   /* пик не срезан дальше чем на шаг */

    /* Движение назад по прямой дальше точками не покрывается. */
    size_t cnt = purrgo_logger_get_track_point_count();
    CHECK(!add(60, -100, 0) || purrgo_logger_get_track_point_count() == cnt + 1);
    purrgo_logger_stop();
}

static void test_expedition_has_wider_tolerance(void)
{
    /* Отклонение 8 м: в STANDARD (допуск 5 м) заметно, в EXPEDITION (допуск 10 м) - нет. */
    begin(LOGGER_MODE_STANDARD);
    walk_north(1, 3);
    CHECK(add(4, 40, 8));
    purrgo_logger_stop();

    begin(LOGGER_MODE_EXPEDITION);
    walk_north(1, 3);                               /* 10 м: вторая точка есть, направление известно */
    CHECK(!add(4, 40, 8));
    CHECK(add(5, 50, 12));                          /* 12 м от линии - уже да */
    purrgo_logger_stop();
}

static void test_expedition_min_step(void)
{
    begin(LOGGER_MODE_EXPEDITION);
    CHECK(!add(1, 7, 0));                           /* 7 м < 10 м: шум */
    CHECK(add(2, 12, 0));                           /* 12 м: направление неизвестно - пишется */
    purrgo_logger_stop();
}

static void test_max_chord(void)
{
    begin(LOGGER_MODE_EXPEDITION);
    CHECK(walk_north(1, 1) == 1);                   /* 10 м: направление */
    int n = walk_north(2, 99);                      /* до 990 м по прямой */
    CHECK(n == 0);                                  /* хорда < 1 км: точек нет */
    CHECK(add(100, 1010, 0));                       /* >= 1 км от последней записанной (10 м) */
    purrgo_logger_stop();
}

static void test_timeout_and_direction_reset(void)
{
    begin(LOGGER_MODE_STANDARD);
    CHECK(add(1, 10, 0));                           /* #2: направление север */

    /* Стоим: точка по таймауту (300 с) записывается, хорда короче шага - направление теряется. */
    purrgo_gnss_solution_t f = mk(302, 10, 1);
    f.speed_knots = 0;
    CHECK(purrgo_logger_add_point(&f));

    /* Тронулись на восток. Направление неизвестно, поэтому первая точка за пределами шума пишется ... */
    CHECK(add(303, 10, 10));
    /* ... а дальше прямо на восток - нет. */
    CHECK(!add(304, 10, 20));
    CHECK(!add(305, 10, 30));
    purrgo_logger_stop();
}

static void test_outlier_reset_drops_direction(void)
{
    begin(LOGGER_MODE_STANDARD);
    CHECK(add(1, 10, 0));
    CHECK(add(2, 20, 8));                           /* заметный поворот: пишется */

    /* Пять согласованных "выбросов" на ~111 км: пятый становится новой опорной точкой. */
    for (int s = 3; s <= 6; s++) {
        purrgo_gnss_solution_t f = mk((uint32_t)s, 0, 0);
        f.lat_1e7 += 1000000;
        CHECK(!purrgo_logger_add_point(&f));
    }
    purrgo_gnss_solution_t f = mk(7, 0, 0);
    f.lat_1e7 += 1000000;
    CHECK(purrgo_logger_add_point(&f));

    /* Старое направление отброшено: первая точка дальше шума пишется независимо от курса, затем прямая не пишется. */
    f = mk(8, 12, 0); f.lat_1e7 += 1000000;
    CHECK(purrgo_logger_add_point(&f));
    f = mk(9, 24, 0); f.lat_1e7 += 1000000;
    CHECK(!purrgo_logger_add_point(&f));
    purrgo_logger_stop();
}

static void test_antipodal_chord_no_overflow(void)
{
    /*
     * Хорда в пол-Земли (допустимая по скорости: 12 ч): векторы вне диапазона
     * целочисленной арифметики считаются изменением, без переполнения (UBSan).
     */
    purrgo_logger_reset();
    fake_fs_reset();
    app_config.tz_offset_minutes = 0;
    purrgo_logger_set_mode(LOGGER_MODE_STANDARD);

    purrgo_gnss_solution_t a = mk(0, 0, 0);
    a.lat_1e7 = 0; a.lon_1e7 = 0;
    CHECK(purrgo_logger_start(&a) && purrgo_logger_add_point(&a));
    purrgo_gnss_solution_t b = a;
    b.hours = 0; b.minutes = 5;                     /* #2 рядом: направление известно */
    b.lat_1e7 = 1000;
    CHECK(purrgo_logger_add_point(&b));

    purrgo_gnss_solution_t c = a;
    c.hours = 12; c.lon_1e7 = 1799999999;           /* ~20 000 км за 12 ч: 463 м/с, не выброс */
    c.lat_1e7 = 1000;
    CHECK(purrgo_logger_add_point(&c));             /* по таймауту */

    purrgo_gnss_solution_t d = c;
    d.hours = 12; d.minutes = 1;
    d.lat_1e7 = 2000;
    CHECK(purrgo_logger_add_point(&d));             /* направление известно, вектор огромный */
    purrgo_logger_stop();
}

static void test_gpx_matches_ram_track(void)
{
    begin(LOGGER_MODE_STANDARD);
    walk_north(1, 60);
    add(61, 600, 20);
    char name[64];
    snprintf(name, sizeof name, "%s", purrgo_logger_get_active_filename());
    size_t n = purrgo_logger_get_track_point_count();
    purrgo_logger_stop();

    uint32_t sz;
    const uint8_t *d = fake_fs_data(name, &sz);
    CHECK(d != NULL);
    if (d) {
        char *t = malloc((size_t)sz + 1u);
        memcpy(t, d, sz);
        t[sz] = 0;
        int c = 0;
        for (const char *q = t; (q = strstr(q, "<trkpt")); q += 6) { c++; }
        CHECK((size_t)c == n);
        CHECK(strstr(t, "</gpx>") != NULL);
        free(t);
    }
}


/* Текст GPX последней сессии (закрывает логгер). Вызывающий освобождает результат. */
static char *finish_and_read(void)
{
    char name[64];
    snprintf(name, sizeof name, "%s", purrgo_logger_get_active_filename());
    purrgo_logger_stop();
    uint32_t sz = 0;
    const uint8_t *d = fake_fs_data(name, &sz);
    if (!d) { return NULL; }
    char *t = malloc((size_t)sz + 1u);
    memcpy(t, d, sz);
    t[sz] = 0;
    return t;
}

/* 2D-фикс: трек пишется (3 спутника достаточно), но без <ele>; с 3D высота появляется. */
static void test_2d_fix_is_recorded_without_elevation(void)
{
    purrgo_logger_reset();
    fake_fs_reset();
    app_config.tz_offset_minutes = 0;
    purrgo_logger_set_mode(LOGGER_MODE_STANDARD);

    purrgo_gnss_solution_t f = mk(0, 0, 0);
    f.fix_type = 2; f.satellites_tracked = 3; f.hdop_100 = 300;
    CHECK(purrgo_logger_start(&f));
    CHECK(purrgo_logger_add_point(&f));                          /* 2D, 3 спутника: пишется */

    f = mk(1, 10, 0); f.fix_type = 2; f.satellites_tracked = 2; f.hdop_100 = 300;
    CHECK(!purrgo_logger_add_point(&f));                         /* 2D, 2 спутника: мало */

    f = mk(2, 20, 0); f.fix_type = 3; f.satellites_tracked = 3; f.hdop_100 = 300;
    CHECK(!purrgo_logger_add_point(&f));                         /* 3D требует 4 спутника */

    f = mk(3, 30, 0); f.fix_type = 1; f.satellites_tracked = 8; f.hdop_100 = 100;
    CHECK(!purrgo_logger_add_point(&f));                         /* фикса нет */

    f = mk(4, 40, 0); f.fix_type = 3; f.satellites_tracked = 4; f.hdop_100 = 300; f.alt_m = 187;
    CHECK(purrgo_logger_add_point(&f));                          /* 3D: пишется, с высотой */

    char *t = finish_and_read();
    CHECK(t != NULL);
    if (t) {
        const char *p1 = strstr(t, "<trkpt");
        const char *p2 = p1 ? strstr(p1 + 6, "<trkpt") : NULL;
        CHECK(p1 && p2);
        if (p1 && p2) {
            const char *e1 = strstr(p1, "<ele>");
            CHECK(e1 == NULL || e1 > p2);                        /* у 2D-точки <ele> нет */
            CHECK(strstr(p1, "<fix>2d</fix>") != NULL && strstr(p1, "<fix>2d</fix>") < p2);
            CHECK(strstr(p2, "<ele>187</ele>") != NULL);         /* у 3D-точки есть */
        }
        free(t);
    }
}

static void test_gpx_quality_tags(void)
{
    /* Порядок по схеме GPX 1.1: ele, time, fix, sat, hdop, extensions. */
    purrgo_logger_reset();
    fake_fs_reset();
    app_config.tz_offset_minutes = 0;
    purrgo_gnss_solution_t f = mk(0, 0, 0);
    f.fix_type = 3; f.fix_quality = 1; f.satellites_tracked = 9; f.hdop_100 = 95; f.speed_knots = 1234;
    CHECK(purrgo_logger_start(&f) && purrgo_logger_add_point(&f));
    char *t = finish_and_read();
    CHECK(t != NULL);
    if (t) {
        const char *ele = strstr(t, "<ele>"), *tm = strstr(t, "<time>"), *fx = strstr(t, "<fix>3d</fix>");
        const char *sat = strstr(t, "<sat>9</sat>"), *hd = strstr(t, "<hdop>0.95</hdop>");
        const char *ex = strstr(t, "<extensions>");
        CHECK(ele && tm && fx && sat && hd && ex);
        CHECK(ele < tm && tm < fx && fx < sat && sat < hd && hd < ex);
        /* 12,34 уз = 6,34 м/с: скорость в формате Garmin TrackPointExtension v2 (м/с). */
        CHECK(strstr(t, "<gpxtpx:TrackPointExtension><gpxtpx:speed>6.34</gpxtpx:speed>") != NULL);
        CHECK(strstr(t, "xmlns=\"http://www.topografix.com/GPX/1/1\"") != NULL);
        CHECK(strstr(t, "xmlns:gpxtpx=\"http://www.garmin.com/xmlschemas/TrackPointExtension/v2\"") != NULL);
        CHECK(strstr(t, "pg:spd") == NULL);
#if defined(PURRGO_TRACK_DIAG) && PURRGO_TRACK_DIAG
        CHECK(strstr(t, "pg:rej") != NULL);
#else
        CHECK(strstr(t, "pg:rej") == NULL);              /* только в диагностической сборке */
#endif
        free(t);
    }

    /* 2D/DGPS, HDOP >= 10, большие значения не ломают разметку. */
    purrgo_logger_reset();
    fake_fs_reset();
    f = mk(0, 0, 0);
    f.fix_type = 3; f.fix_quality = 2; f.satellites_tracked = 14; f.hdop_100 = 1005; f.speed_knots = -5;
    CHECK(purrgo_logger_start(&f));
    f.hdop_100 = 400;                                    /* HDOP 4.00 проходит фильтр (<= 5.0) */
    CHECK(purrgo_logger_add_point(&f));
    t = finish_and_read();
    if (t) {
        CHECK(strstr(t, "<fix>dgps</fix>") && strstr(t, "<sat>14</sat>") && strstr(t, "<hdop>4.00</hdop>"));
        CHECK(strstr(t, "<gpxtpx:speed>0.00</gpxtpx:speed>") != NULL);  /* отрицательная скорость -> 0 */
        free(t);
    }

    /* Параметры, которых приёмник не присылает (0), не пишутся. */
    purrgo_logger_reset();
    fake_fs_reset();
    f = mk(0, 0, 0);
    CHECK(purrgo_logger_start(&f) && purrgo_logger_add_point(&f));
    t = finish_and_read();
    if (t) {
        CHECK(!strstr(t, "<fix>") && !strstr(t, "<sat>") && !strstr(t, "<hdop>"));
        CHECK(strstr(t, "<gpxtpx:speed>") != NULL);
        free(t);
    }
}

/* Порог стоянки при известной sAcc (UBX): не ниже 1,5 * sAcc, но не выше 4 уз. */
static void test_stationary_follows_sacc(void)
{
    purrgo_gnss_solution_t f;

    /* Без оценок точности: порог 0,5 уз, скорость 1,5 уз - движение (направление неизвестно -> пишется). */
    begin(LOGGER_MODE_STANDARD);
    f = mk(1, 10, 0); f.speed_knots = 150;
    CHECK(purrgo_logger_add_point(&f));
    purrgo_logger_stop();

    /* sAcc 1 м/с (= 194 сотых узла): порог 1,5 * 194 = 291, скорость 150 не отличима от нуля. */
    begin(LOGGER_MODE_STANDARD);
    f = mk(1, 10, 0); f.speed_knots = 150; f.acc_valid = true; f.hacc_mm = 3000; f.sacc_mm_s = 1000;
    CHECK(!purrgo_logger_add_point(&f));
    f = mk(2, 10, 0); f.speed_knots = 300; f.acc_valid = true; f.hacc_mm = 3000; f.sacc_mm_s = 1000;
    CHECK(purrgo_logger_add_point(&f));                   /* 3 уз > 2,91 уз: движение */
    purrgo_logger_stop();

    /* Малая sAcc порог не снижает: ниже 0,5 уз всегда стоим. */
    begin(LOGGER_MODE_STANDARD);
    f = mk(1, 10, 0); f.speed_knots = 40; f.acc_valid = true; f.hacc_mm = 1000; f.sacc_mm_s = 10;
    CHECK(!purrgo_logger_add_point(&f));
    purrgo_logger_stop();

    /* Недостоверная огромная sAcc: порог не выше 4 уз - велосипед (>4 уз) не "останавливается". */
    begin(LOGGER_MODE_STANDARD);
    f = mk(1, 10, 0); f.speed_knots = 390; f.acc_valid = true; f.hacc_mm = 3000; f.sacc_mm_s = 5000;
    CHECK(!purrgo_logger_add_point(&f));
    f = mk(2, 10, 0); f.speed_knots = 410; f.acc_valid = true; f.hacc_mm = 3000; f.sacc_mm_s = 5000;
    CHECK(purrgo_logger_add_point(&f));
    purrgo_logger_stop();

    /* Точка по таймауту пишется и на стоянке. */
    begin(LOGGER_MODE_STANDARD);
    f = mk(301, 0, 0); f.speed_knots = 0; f.acc_valid = true; f.hacc_mm = 3000; f.sacc_mm_s = 1000;
    CHECK(purrgo_logger_add_point(&f));
    purrgo_logger_stop();
}

/* Направление отрезка по курсу приёмника (скорость от 2 м/с) вместо хорды. */
static purrgo_gnss_solution_t with_course(purrgo_gnss_solution_t f, uint32_t c100, int32_t knots_100)
{
    f.course_valid = true; f.course_deg_100 = (int32_t)c100; f.speed_knots = knots_100;
    return f;
}

static void begin_course(uint32_t c100, int32_t knots_100)
{
    purrgo_logger_reset();
    fake_fs_reset();
    app_config.tz_offset_minutes = 0;
    purrgo_logger_set_mode(LOGGER_MODE_STANDARD);
    purrgo_gnss_solution_t f = with_course(mk(0, 0, 0), c100, knots_100);
    CHECK(purrgo_logger_start(&f));
    CHECK(purrgo_logger_add_point(&f));
}

static void test_course_direction(void)
{
    purrgo_gnss_solution_t f;

    /* Курс на север известен сразу: вторая точка по прямой не пишется (по хорде писалась бы). */
    begin_course(0, 500);
    f = with_course(mk(1, 10, 0), 0, 500);
    CHECK(!purrgo_logger_add_point(&f));
    f = with_course(mk(2, 20, 8), 0, 500);                      /* 8 м вбок: заметно */
    CHECK(purrgo_logger_add_point(&f));
    purrgo_logger_stop();

    /* Курс на восток, а точка ушла на север: отклонение. */
    begin_course(9000, 500);
    f = with_course(mk(1, 10, 0), 9000, 500);
    CHECK(purrgo_logger_add_point(&f));
    purrgo_logger_stop();

    /* Разворот: курс на север, точка позади последней - пишется. */
    begin_course(0, 500);
    f = with_course(mk(1, -10, 0), 0, 500);
    CHECK(purrgo_logger_add_point(&f));
    purrgo_logger_stop();

    /* Медленно (< 2 м/с) курс шумит и не используется: направление неизвестно, вторая точка пишется. */
    begin_course(0, 300);
    f = with_course(mk(1, 10, 0), 0, 300);
    CHECK(purrgo_logger_add_point(&f));
    purrgo_logger_stop();

    /* Курс без признака валидности не используется. */
    purrgo_logger_reset();
    fake_fs_reset();
    app_config.tz_offset_minutes = 0;
    f = mk(0, 0, 0); f.course_valid = false; f.course_deg_100 = 0; f.speed_knots = 500;
    CHECK(purrgo_logger_start(&f) && purrgo_logger_add_point(&f));
    f = mk(1, 10, 0); f.speed_knots = 500;
    CHECK(purrgo_logger_add_point(&f));
    purrgo_logger_stop();
}

static void test_course_all_quadrants(void)
{
    /*
     * Таблица синуса и квадранты: для каждого курса точка в 20 м ВДОЛЬ курса не пишется,
     * в 20 м ПОПЕРЁК - пишется. Курсы - во всех квадрантах, с дробной частью градуса.
     */
    static const uint32_t courses[] = { 0, 4500, 9000, 13500, 18000, 22500, 27000, 31500, 35999, 1234, 20001 };
    for (size_t i = 0; i < sizeof courses / sizeof courses[0]; i++) {
        uint32_t c = courses[i];
        double rad = (double)c / 100.0 * 3.14159265358979323846 / 180.0;
        int dn = (int)(20.0 * cos(rad) + (cos(rad) >= 0 ? 0.5 : -0.5));
        int de = (int)(20.0 * sin(rad) + (sin(rad) >= 0 ? 0.5 : -0.5));

        begin_course(c, 500);
        purrgo_gnss_solution_t f = with_course(mk(1, dn, de), c, 500);
        CHECK(!purrgo_logger_add_point(&f));                    /* вдоль курса */
        f = with_course(mk(2, -de, dn), c, 500);                /* поперёк: (north, east) = (-de, dn) */
        CHECK(purrgo_logger_add_point(&f));
        purrgo_logger_stop();
    }
}

/* "Мягкая" стоянка: эпоха со скоростью ниже порога проходит, если ушла от последней точки на 15 м и больше. */
static void test_stationary_gate(void)
{
    purrgo_gnss_solution_t f;

    /* Внутри зазора - стоянка (скорость 0,1 уз, 10 м от последней записанной). */
    begin(LOGGER_MODE_STANDARD);
    f = mk(1, 10, 0); f.speed_knots = 10;
    CHECK(!purrgo_logger_add_point(&f));
    /* За зазором (20 м): приёмник "стоит", но позиция ушла - это движение (старт при плохом приёме). */
    f = mk(2, 20, 0); f.speed_knots = 10;
    CHECK(purrgo_logger_add_point(&f));
    purrgo_logger_stop();

    /* То же при известной sAcc: скорость в пределах 1,5 sAcc, но позиция ушла на 20 м. */
    begin(LOGGER_MODE_STANDARD);
    f = mk(1, 10, 0); f.speed_knots = 150; f.acc_valid = true; f.hacc_mm = 9000; f.sacc_mm_s = 1500;
    CHECK(!purrgo_logger_add_point(&f));
    f = mk(2, 20, 0); f.speed_knots = 150; f.acc_valid = true; f.hacc_mm = 9000; f.sacc_mm_s = 1500;
    CHECK(purrgo_logger_add_point(&f));
    purrgo_logger_stop();

    /* Зазор растёт с hAcc (1,5 hAcc): при hAcc 20 м он 30 м - 20 м от последней точки ещё шум, 35 м - уже нет. */
    begin(LOGGER_MODE_STANDARD);
    f = mk(1, 20, 0); f.speed_knots = 10; f.acc_valid = true; f.hacc_mm = 20000; f.sacc_mm_s = 1500;
    CHECK(!purrgo_logger_add_point(&f));
    f = mk(2, 35, 0); f.speed_knots = 10; f.acc_valid = true; f.hacc_mm = 20000; f.sacc_mm_s = 1500;
    CHECK(purrgo_logger_add_point(&f));
    purrgo_logger_stop();

    /* Шум на месте (до 14 м) по-прежнему не пишется. */
    begin(LOGGER_MODE_STANDARD);
    for (int t = 1; t <= 10; t++) {
        f = mk((uint32_t)t, (t & 1) ? 9 : -9, (t & 2) ? 7 : -7); f.speed_knots = 20;
        CHECK(!purrgo_logger_add_point(&f));
    }
    purrgo_logger_stop();
}

/* Курс как направление - только при хорошей точности позиции (hAcc <= 5 м). */
static void test_course_needs_good_accuracy(void)
{
    purrgo_gnss_solution_t f;

    /* Хорошая точность (hAcc 3 м): курс на север известен, точка по прямой не пишется. */
    purrgo_logger_reset();
    fake_fs_reset();
    app_config.tz_offset_minutes = 0;
    f = with_course(mk(0, 0, 0), 0, 500); f.acc_valid = true; f.hacc_mm = 3000; f.sacc_mm_s = 100;
    CHECK(purrgo_logger_start(&f) && purrgo_logger_add_point(&f));
    f = with_course(mk(1, 10, 0), 0, 500); f.acc_valid = true; f.hacc_mm = 3000; f.sacc_mm_s = 100;
    CHECK(!purrgo_logger_add_point(&f));
    purrgo_logger_stop();

    /* Плохая точность (hAcc 8 м): курс не используется, направление неизвестно - вторая точка пишется. */
    purrgo_logger_reset();
    fake_fs_reset();
    app_config.tz_offset_minutes = 0;
    f = with_course(mk(0, 0, 0), 0, 500); f.acc_valid = true; f.hacc_mm = 8000; f.sacc_mm_s = 100;
    CHECK(purrgo_logger_start(&f) && purrgo_logger_add_point(&f));
    f = with_course(mk(1, 10, 0), 0, 500); f.acc_valid = true; f.hacc_mm = 8000; f.sacc_mm_s = 100;
    CHECK(purrgo_logger_add_point(&f));
    purrgo_logger_stop();
}

int main(void)
{
    test_stationary_gate();
    test_course_needs_good_accuracy();
    test_stationary_follows_sacc();
    test_course_direction();
    test_course_all_quadrants();
    test_gpx_quality_tags();
    test_2d_fix_is_recorded_without_elevation();
    test_straight_line_is_thinned();
    test_speed_change_is_not_a_change();
    test_corner_is_recorded();
    test_small_deviation_is_ignored();
    test_there_and_back_keeps_turnaround();
    test_expedition_has_wider_tolerance();
    test_expedition_min_step();
    test_max_chord();
    test_timeout_and_direction_reset();
    test_outlier_reset_drops_direction();
    test_antipodal_chord_no_overflow();
    test_gpx_matches_ram_track();
    return test_finish("test_track_filter");
}
