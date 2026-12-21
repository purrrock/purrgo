/*
 * Хост-тест App/Src/drv/gnss_duty.c (шаг 7.8):
 * Автомат src/core/gnss/gnss_duty.c (tests/host/run.sh).
 *
 * Проверяется политика окон GNSS:
 *   - включение, ожидание фикса, приём фикса и выключение, период между началами включений;
 *   - ожидание хорошей точности (HOLD) и приём любого фикса по истечении ожидания;
 *   - промахи: пауза 30 с, затем удваивается до 600 с, успех возвращает период;
 *   - горячий таймаут при промахах не растёт; холодный (первое включение, старый фикс, время неизвестно, BBR потерян)
 *     растёт на шаг до предела;
 *   - непрерывного режима нет: сколько бы ни было медленных окон подряд, после фикса приёмник выключается (7.8b убран);
 *   - устаревшее решение (fix_seq не растёт) фиксом не считается;
 *   - переполнение 32-битного счётчика времени, срок действия фикса, события для лога, остановка.
 * Модуль чистый: приёмник и часы заменены записывающими заглушками.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "purrgo/gnss_duty.h"

#include <stdlib.h>

/* Нужна связываемому коду ядра. */
uint32_t purrgo_system_time_ms(void) { return 0U; }

static int g_checks, g_failures;

#define CHECK(c)                                          \
  do                                                      \
  {                                                       \
    g_checks++;                                           \
    if (!(c))                                             \
    {                                                     \
      g_failures++;                                       \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
    }                                                     \
  } while (0)

typedef struct {
    purrgo_gnss_duty_t d;
    uint32_t now;
    purrgo_gnss_duty_input_t in;
    int on, off;
    bool powered;
    uint32_t t_on_last;     /* момент последнего включения */
    uint32_t t_off_last;    /* момент последнего выключения */
} sim_t;

static void op_on(void *c)   { sim_t *s = c; s->on++;  s->powered = true;  s->t_on_last = s->now; }
static void op_off(void *c)  { sim_t *s = c; s->off++; s->powered = false; s->t_off_last = s->now; }

/* Параметры не зависят от значений по умолчанию в gnss_duty.h. */
static purrgo_gnss_duty_cfg_t cfg_test(void)
{
    purrgo_gnss_duty_cfg_t c;

    memset(&c, 0, sizeof c);
    c.period_ms = 15000U;
    c.fix_timeout_ms = 25000U;
    c.cold_timeout_ms = 90000U;
    c.cold_step_ms = 60000U;
    c.cold_max_ms = 240000U;
    c.cold_age_ms = 7200000U;
    c.hold_ms = 3000U;
    c.accept_hacc_mm = 30000U;
    c.best_hacc_mm = 100000U;
    c.min_pause_ms = 1000U;
    c.miss_pause_ms = 30000U;
    c.backoff_max_ms = 600000U;
    c.min_fix_type = 3U;
    return c;
}

static void sim_init(sim_t *s, purrgo_gnss_duty_cfg_t cfg, uint32_t t0)
{
    static const purrgo_gnss_duty_ops_t ops = { op_on, op_off };

    memset(s, 0, sizeof *s);
    s->now = t0;
    purrgo_gnss_duty_init(&s->d, &cfg, &ops, s);
}

/* Новое решение приёмника (растёт fix_seq). */
static void epoch(sim_t *s, bool valid, uint8_t fix_type, bool time_valid, uint32_t hacc_mm)
{
    s->in.fix_seq++;
    s->in.valid = valid;
    s->in.fix_type = fix_type;
    s->in.time_valid = time_valid;
    s->in.acc_valid = (hacc_mm != 0xFFFFFFFFU);
    s->in.hacc_mm = hacc_mm;
}

/* Хорошее 3D-решение с точностью 5 м. */
static void good_epoch(sim_t *s) { epoch(s, true, 3U, true, 5000U); }

/* Главный цикл: такт каждые 100 мс. */
static void step(sim_t *s, uint32_t ms)
{
    for (uint32_t t = 0U; t < ms; t += 100U) {
        s->now += 100U;
        purrgo_gnss_duty_tick(&s->d, s->now, &s->in);
    }
}

/* Идти тактами, пока не выполнится условие или не пройдёт limit_ms. */
static void step_until_on(sim_t *s, int on_before, uint32_t limit_ms)
{
    for (uint32_t t = 0U; (t < limit_ms) && (s->on == on_before); t += 100U) {
        step(s, 100U);
    }
}

static void test_cfg_default_from_macros(void)
{
    purrgo_gnss_duty_cfg_t c;

    purrgo_gnss_duty_cfg_default(&c);
    CHECK(c.period_ms == (uint32_t)PURRGO_GNSS_TRACKER_PERIOD_S * 1000U);
    CHECK(c.fix_timeout_ms == (uint32_t)PURRGO_GNSS_DUTY_FIX_TIMEOUT_S * 1000U);
    CHECK(c.cold_timeout_ms == (uint32_t)PURRGO_GNSS_DUTY_COLD_TIMEOUT_S * 1000U);
    CHECK(c.accept_hacc_mm == (uint32_t)PURRGO_GNSS_DUTY_ACCEPT_HACC_M * 1000U);
    CHECK(c.backoff_max_ms == (uint32_t)PURRGO_GNSS_DUTY_BACKOFF_MAX_S * 1000U);
    CHECK(c.cold_step_ms == (uint32_t)PURRGO_GNSS_DUTY_COLD_STEP_S * 1000U);
    CHECK(c.cold_max_ms == (uint32_t)PURRGO_GNSS_DUTY_COLD_TIMEOUT_MAX_S * 1000U);
    CHECK(c.cold_max_ms >= c.cold_timeout_ms);
    CHECK(c.miss_pause_ms == (uint32_t)PURRGO_GNSS_DUTY_MISS_PAUSE_S * 1000U);
    CHECK(c.miss_pause_ms == 30000U && c.backoff_max_ms == 600000U && c.fix_timeout_ms == 25000U);
    CHECK(c.cold_timeout_ms == 90000U && c.cold_step_ms == 60000U && c.cold_max_ms == 240000U);
    CHECK(c.cold_age_ms == 7200000U && c.hold_ms == 3000U && c.accept_hacc_mm == 30000U);
    CHECK(c.min_fix_type == PURRGO_GNSS_DUTY_MIN_FIX_TYPE);
    CHECK(c.min_fix_type == 2U && c.best_hacc_mm == (uint32_t)PURRGO_GNSS_DUTY_BEST_HACC_M * 1000U && c.best_hacc_mm == 100000U);
    /* Холодный таймаут длиннее горячего, а горячий короче периода пауз: иначе цикл бессмыслен. */
    CHECK(c.cold_timeout_ms > c.fix_timeout_ms);
    CHECK(c.min_pause_ms < c.period_ms);
}

static void test_start_powers_on(void)
{
    sim_t s;

    sim_init(&s, cfg_test(), 5000U);
    CHECK(s.d.state == PURRGO_GNSS_DUTY_STOPPED);
    CHECK(purrgo_gnss_duty_wait_ms(&s.d, s.now) == UINT32_MAX);

    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    CHECK(s.d.state == PURRGO_GNSS_DUTY_SEARCH);
    CHECK(s.on == 1 && s.off == 0 && s.powered);
    CHECK(!s.d.long_timeout);                                       /* фикс был при входе: старт горячий */
    CHECK(purrgo_gnss_duty_wait_ms(&s.d, s.now) == 25000U);

    sim_t c;
    sim_init(&c, cfg_test(), 5000U);
    purrgo_gnss_duty_start(&c.d, c.now, &c.in, false);
    CHECK(c.d.long_timeout);                                        /* фикса не было: холодный старт */
    CHECK(purrgo_gnss_duty_wait_ms(&c.d, c.now) == 90000U);
}

static void test_fix_accepted_and_period(void)
{
    sim_t s;

    sim_init(&s, cfg_test(), 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    step(&s, 3000U);
    CHECK(s.off == 0);                                              /* фикса ещё нет */
    good_epoch(&s);
    step(&s, 100U);
    CHECK(s.off == 1 && !s.powered);                                /* точность хорошая: принят сразу, EN = Low */
    CHECK(s.d.state == PURRGO_GNSS_DUTY_OFF);
    CHECK(s.d.last_ttf_ms >= 3000U && s.d.last_ttf_ms <= 3200U);
    CHECK(s.d.misses == 0U);

    /* Следующее включение через период от начала предыдущего (пауза = период - время работы). */
    const uint32_t wait = purrgo_gnss_duty_wait_ms(&s.d, s.now);

    CHECK(wait >= 11700U && wait <= 12000U);
    step(&s, wait - 100U);
    CHECK(s.on == 1);
    step(&s, 100U);
    CHECK(s.on == 2 && s.powered);
    CHECK(s.t_on_last - 0U >= 14900U && s.t_on_last <= 15200U);      /* ~15 с от первого включения */
    CHECK(s.d.state == PURRGO_GNSS_DUTY_SEARCH);
}

static void test_pause_not_below_minimum(void)
{
    sim_t s;
    purrgo_gnss_duty_cfg_t c = cfg_test();

    /* Поиск длился дольше периода (но успешно): пауза всё равно не меньше минимальной. */
    sim_init(&s, c, 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    step(&s, 20000U);
    good_epoch(&s);
    step(&s, 100U);
    CHECK(s.off == 1);
    CHECK(purrgo_gnss_duty_wait_ms(&s.d, s.now) >= 900U && purrgo_gnss_duty_wait_ms(&s.d, s.now) <= 1000U);
}

static void test_stale_solution_is_ignored(void)
{
    sim_t s;

    /* От прошлого цикла в решении осталась валидная позиция, но новых решений приёмник ещё не выдал. */
    sim_init(&s, cfg_test(), 0U);
    good_epoch(&s);                                                 /* fix_seq = 1, valid */
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    step(&s, 10000U);
    CHECK(s.off == 0 && s.d.state == PURRGO_GNSS_DUTY_SEARCH);      /* старое решение фиксом не считается */
    good_epoch(&s);                                                 /* новое решение */
    step(&s, 100U);
    CHECK(s.off == 1);
}

static void test_fix_type_and_validity_required(void)
{
    sim_t s;

    sim_init(&s, cfg_test(), 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    epoch(&s, true, 2U, true, 5000U);                               /* 2D при минимуме 3D */
    step(&s, 100U);
    epoch(&s, false, 1U, true, 5000U);                              /* gnssFixOK = 0 и тип "нет фикса" */
    step(&s, 100U);
    epoch(&s, false, 0U, true, 5000U);                              /* gnssFixOK = 0 и тип не передан */
    step(&s, 100U);
    epoch(&s, true, 1U, true, 5000U);                               /* valid, но приёмник сам пишет "нет фикса" */
    step(&s, 100U);
    CHECK(s.off == 0 && s.d.state == PURRGO_GNSS_DUTY_SEARCH);

    sim_t u;

    /* Тип фикса не передан (NMEA без GSA, тип 0): по признаку valid фикс принимается. */
    sim_init(&u, cfg_test(), 0U);
    purrgo_gnss_duty_start(&u.d, u.now, &u.in, true);
    epoch(&u, true, 0U, true, 5000U);
    step(&u, 100U);
    CHECK(u.off == 1);

    purrgo_gnss_duty_cfg_t c = cfg_test();
    sim_t t;

    c.min_fix_type = 2U;                                            /* 2D разрешён настройкой */
    sim_init(&t, c, 0U);
    purrgo_gnss_duty_start(&t.d, t.now, &t.in, true);
    epoch(&t, true, 2U, true, 5000U);
    step(&t, 100U);
    CHECK(t.off == 1);
}

static void test_best_available_fix(void)
{
    sim_t s;

    /* 3D без gnssFixOK, hAcc 35 м (7.8b-1): окно не кончается промахом, а ждёт HOLD и принимает лучший доступный. */
    sim_init(&s, cfg_test(), 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    step(&s, 2000U);
    epoch(&s, false, 3U, true, 35000U);
    step(&s, 100U);
    CHECK(s.d.state == PURRGO_GNSS_DUTY_HOLD && s.off == 0 && s.d.best_only);
    step(&s, 3000U);
    CHECK(s.off == 1 && s.d.state == PURRGO_GNSS_DUTY_OFF && s.d.misses == 0U);
    CHECK(strcmp(s.d.why, "best available") == 0 && s.d.last_hacc_mm == 35000U);
    CHECK(s.d.last_ttf_ms >= 2000U && s.d.last_ttf_ms <= 2200U && s.d.last_on_ms >= 5000U && s.d.last_on_ms <= 5300U);
    const uint32_t wait = purrgo_gnss_duty_wait_ms(&s.d, s.now);

    CHECK(wait >= 9000U && wait <= 10000U);                         /* обычная пауза периода, а не лестница промахов */

    /* Достаточная точность (20 м) принимается сразу, тоже как лучший доступный. */
    sim_t t;

    sim_init(&t, cfg_test(), 0U);
    purrgo_gnss_duty_start(&t.d, t.now, &t.in, true);
    epoch(&t, false, 3U, true, 20000U);
    step(&t, 100U);
    CHECK(t.off == 1 && strcmp(t.d.why, "best available") == 0);

    /* Потом пришёл настоящий фикс с хорошей точностью: причина "fix". */
    sim_t u;

    sim_init(&u, cfg_test(), 0U);
    purrgo_gnss_duty_start(&u.d, u.now, &u.in, true);
    epoch(&u, false, 3U, true, 40000U);
    step(&u, 1000U);
    CHECK(u.d.state == PURRGO_GNSS_DUTY_HOLD && u.d.best_only);
    epoch(&u, true, 3U, true, 12000U);
    step(&u, 100U);
    CHECK(u.off == 1 && strcmp(u.d.why, "fix") == 0 && !u.d.best_only);

    /* Настоящий фикс с плохой точностью и без улучшения: причина прежняя, не "best available". */
    sim_t v;

    sim_init(&v, cfg_test(), 0U);
    purrgo_gnss_duty_start(&v.d, v.now, &v.in, true);
    epoch(&v, false, 3U, true, 40000U);
    step(&v, 500U);
    epoch(&v, true, 3U, true, 60000U);
    step(&v, 3300U);
    CHECK(v.off == 1 && strcmp(v.d.why, "accuracy not reached") == 0);
}

static void test_best_available_limits(void)
{
    sim_t s;

    /* hAcc хуже предела 100 м: не фикс, окно кончается промахом. */
    sim_init(&s, cfg_test(), 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    epoch(&s, false, 3U, true, 150000U);
    step(&s, 26000U);
    CHECK(s.off == 1 && s.d.misses == 1U && strcmp(s.d.why, "timeout") == 0);

    /* hAcc неизвестна (acc_valid = false): не фикс. */
    sim_t t;

    sim_init(&t, cfg_test(), 0U);
    purrgo_gnss_duty_start(&t.d, t.now, &t.in, true);
    epoch(&t, false, 3U, true, 0xFFFFFFFFU);
    step(&t, 26000U);
    CHECK(t.d.misses == 1U);

    /* best_hacc_mm = 0: выключено. */
    sim_t u;
    purrgo_gnss_duty_cfg_t c = cfg_test();

    c.best_hacc_mm = 0U;
    sim_init(&u, c, 0U);
    purrgo_gnss_duty_start(&u.d, u.now, &u.in, true);
    epoch(&u, false, 3U, true, 5000U);
    step(&u, 26000U);
    CHECK(u.d.misses == 1U);

    /* 2D без gnssFixOK при минимуме 3D (cfg_test) не годится, при минимуме 2D годится. */
    sim_t v;

    sim_init(&v, cfg_test(), 0U);
    purrgo_gnss_duty_start(&v.d, v.now, &v.in, true);
    epoch(&v, false, 2U, true, 20000U);
    step(&v, 100U);
    CHECK(v.off == 0 && v.d.state == PURRGO_GNSS_DUTY_SEARCH);

    sim_t w;
    purrgo_gnss_duty_cfg_t c2 = cfg_test();

    c2.min_fix_type = 2U;
    sim_init(&w, c2, 0U);
    purrgo_gnss_duty_start(&w.d, w.now, &w.in, true);
    epoch(&w, false, 2U, true, 20000U);
    step(&w, 100U);
    CHECK(w.off == 1 && strcmp(w.d.why, "best available") == 0);

    /* Новое окно начинает с best_only = false. */
    sim_t x;

    sim_init(&x, cfg_test(), 0U);
    purrgo_gnss_duty_start(&x.d, x.now, &x.in, true);
    epoch(&x, false, 3U, true, 20000U);
    step(&x, 100U);
    CHECK(x.off == 1);
    step_until_on(&x, 1, 60000U);
    CHECK(x.d.state == PURRGO_GNSS_DUTY_SEARCH && !x.d.best_only);
}

static void test_hold_waits_for_accuracy(void)
{
    sim_t s;

    sim_init(&s, cfg_test(), 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    step(&s, 2000U);
    epoch(&s, true, 3U, true, 80000U);                              /* фикс есть, точность 80 м */
    step(&s, 100U);
    CHECK(s.d.state == PURRGO_GNSS_DUTY_HOLD && s.off == 0);
    step(&s, 900U);
    epoch(&s, true, 3U, true, 12000U);                              /* точность 12 м: принять */
    step(&s, 100U);
    CHECK(s.off == 1 && s.d.state == PURRGO_GNSS_DUTY_OFF);
}

static void test_hold_gives_up_after_hold_ms(void)
{
    sim_t s;

    sim_init(&s, cfg_test(), 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    epoch(&s, true, 3U, true, 80000U);
    step(&s, 100U);
    CHECK(s.d.state == PURRGO_GNSS_DUTY_HOLD);
    CHECK(purrgo_gnss_duty_wait_ms(&s.d, s.now) <= 3000U);
    for (int i = 0; i < 25; i++) {                                  /* точность не улучшается, эпохи идут */
        step(&s, 100U);
        epoch(&s, true, 3U, true, 80000U);
    }
    CHECK(s.off == 0);                                              /* ещё не прошло 3 с */
    step(&s, 1000U);
    CHECK(s.off == 1);                                              /* ожидание кончилось: принят любой фикс */
    CHECK(s.d.misses == 0U);
}

static void test_hold_without_accuracy_info(void)
{
    sim_t s;

    sim_init(&s, cfg_test(), 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    epoch(&s, true, 3U, true, 0xFFFFFFFFU);                         /* точность неизвестна (NMEA без UBX) */
    step(&s, 100U);
    CHECK(s.d.state == PURRGO_GNSS_DUTY_HOLD);
    step(&s, 3100U);
    CHECK(s.off == 1);
}

static void test_hold_disabled(void)
{
    sim_t s;
    purrgo_gnss_duty_cfg_t c = cfg_test();

    c.hold_ms = 0U;
    sim_init(&s, c, 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    epoch(&s, true, 3U, true, 90000U);                              /* точность плохая, но ожидания нет */
    step(&s, 100U);
    CHECK(s.off == 1);
}

static void test_miss_backoff_ladder(void)
{
    sim_t s;
    const uint32_t expect_pause_s[] = { 30U, 60U, 120U, 240U, 480U, 600U, 600U };

    sim_init(&s, cfg_test(), 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);

    for (unsigned i = 0U; i < sizeof expect_pause_s / sizeof expect_pause_s[0]; i++) {
        const int on_before = s.on;
        const int off_before = s.off;

        step(&s, 25000U);                                           /* таймаут: фикса нет */
        CHECK(s.off == off_before + 1);
        CHECK(s.d.misses == (uint16_t)(i + 1U));
        const uint32_t wait = purrgo_gnss_duty_wait_ms(&s.d, s.now);

        CHECK(wait <= expect_pause_s[i] * 1000U && wait + 200U >= expect_pause_s[i] * 1000U);
        step_until_on(&s, on_before, 700000U);
        CHECK(s.on == on_before + 1);
    }
    CHECK(s.d.misses_total == 7U);
}

static void test_timeout_does_not_grow_after_misses(void)
{
    sim_t s;

    sim_init(&s, cfg_test(), 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    for (int i = 0; i < 3; i++) {
        const int on_before = s.on;

        step(&s, 25000U);
        step_until_on(&s, on_before, 400000U);
        CHECK(purrgo_gnss_duty_wait_ms(&s.d, s.now) <= 25000U);     /* таймаут прежний: горячий старт */
        CHECK(!s.d.long_timeout);
    }
}

static void test_success_restores_period(void)
{
    sim_t s;

    sim_init(&s, cfg_test(), 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    for (int i = 0; i < 3; i++) {                                   /* три промаха: паузы 30, 60, 120 с */
        const int on_before = s.on;

        step(&s, 25000U);
        step_until_on(&s, on_before, 400000U);
    }
    CHECK(s.d.misses == 3U);
    step(&s, 2000U);
    good_epoch(&s);
    step(&s, 100U);
    CHECK(s.d.misses == 0U && s.off == 4);
    const uint32_t wait = purrgo_gnss_duty_wait_ms(&s.d, s.now);

    CHECK(wait >= 12000U && wait <= 13100U);                        /* снова около периода (15 с - ~2,1 с) */
}

static void test_cold_when_time_unknown(void)
{
    sim_t s;

    /* Старт горячий (фикс при входе был), но приёмник сообщает, что времени не знает (BBR пуст). */
    sim_init(&s, cfg_test(), 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    CHECK(purrgo_gnss_duty_wait_ms(&s.d, s.now) == 25000U);
    epoch(&s, false, 1U, false, 0xFFFFFFFFU);
    step(&s, 100U);
    CHECK(s.d.long_timeout);
    CHECK(purrgo_gnss_duty_wait_ms(&s.d, s.now) > 80000U);          /* срок вырос до холодного (90 с) */
    step(&s, 30000U);
    CHECK(s.off == 0);                                              /* горячий срок прошёл, ждём дальше */
    step(&s, 60000U);
    CHECK(s.off == 1 && s.d.misses == 1U);                          /* холодный срок вышел без фикса */
}

/* Холодное окно растёт после каждого промаха подряд до предела; горячее не растёт; фикс возвращает первое окно. */
static void test_cold_window_grows(void)
{
    sim_t s;
    const uint32_t expect_window_s[] = { 90U, 150U, 210U, 240U, 240U };

    sim_init(&s, cfg_test(), 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, false);              /* холодный старт: фикса не было */

    for (unsigned i = 0U; i < sizeof expect_window_s / sizeof expect_window_s[0]; i++) {
        const int on_before = s.on;
        const int off_before = s.off;
        const uint32_t w = purrgo_gnss_duty_wait_ms(&s.d, s.now);

        CHECK(s.d.state == PURRGO_GNSS_DUTY_SEARCH);
        CHECK(w <= expect_window_s[i] * 1000U && w + 200U >= expect_window_s[i] * 1000U);
        CHECK(purrgo_gnss_duty_fix_timeout_ms(&s.d) ==
              s.d.last_pause_ms + expect_window_s[i] * 1000U + 10000U);
        step(&s, expect_window_s[i] * 1000U - 1000U);
        CHECK(s.off == off_before);                                 /* окно ещё не вышло */
        step(&s, 1500U);
        CHECK(s.off == off_before + 1 && s.d.misses == (uint16_t)(i + 1U));
        step_until_on(&s, on_before, 700000U);
        CHECK(s.on == on_before + 1);
    }

    /* Фикс на пятом окне (184 с, как в полевом логе): принят, счёт промахов сброшен. */
    step(&s, 184000U);
    CHECK(s.off == 5);
    epoch(&s, true, 3U, true, 5000U);
    step(&s, 100U);
    CHECK(s.d.misses == 0U && s.off == 6);

    /* Горячий старт после промахов не растёт: окно 25 с. */
    sim_t h;

    sim_init(&h, cfg_test(), 0U);
    purrgo_gnss_duty_start(&h.d, h.now, &h.in, true);
    step(&h, 26000U);
    CHECK(h.d.misses == 1U);
    step_until_on(&h, 1, 100000U);
    CHECK(purrgo_gnss_duty_wait_ms(&h.d, h.now) <= 25000U);
}

static void test_cold_step_zero_keeps_window(void)
{
    sim_t s;
    purrgo_gnss_duty_cfg_t c = cfg_test();

    c.cold_step_ms = 0U;
    sim_init(&s, c, 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, false);
    step(&s, 91000U);
    CHECK(s.d.misses == 1U);
    step_until_on(&s, 1, 100000U);
    CHECK(purrgo_gnss_duty_wait_ms(&s.d, s.now) <= 90000U);
}

static void test_time_known_keeps_hot_timeout(void)
{
    sim_t s;

    sim_init(&s, cfg_test(), 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    epoch(&s, false, 1U, true, 0xFFFFFFFFU);                        /* время известно, фикса ещё нет */
    step(&s, 100U);
    CHECK(!s.d.long_timeout);
    step(&s, 25000U);
    CHECK(s.off == 1);
}

static void test_time_known_later_does_not_shrink_cold_timeout(void)
{
    sim_t s;

    sim_init(&s, cfg_test(), 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, false);              /* холодный старт */
    epoch(&s, false, 1U, true, 0xFFFFFFFFU);
    step(&s, 100U);
    CHECK(s.d.long_timeout);                                        /* знание времени срок не сокращает */
}

static void test_cold_after_old_fix(void)
{
    sim_t s;
    purrgo_gnss_duty_cfg_t c = cfg_test();

    c.cold_age_ms = 60000U;                                         /* эфемериды "живут" минуту */
    sim_init(&s, c, 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    good_epoch(&s);
    step(&s, 100U);
    CHECK(s.off == 1);
    for (int i = 0; i < 2; i++) {                                   /* два промаха: 25 + 15 + 25 + 30 с */
        const int on_before = s.on;

        step_until_on(&s, on_before, 100000U);
        CHECK(!s.d.long_timeout || i > 0);
        step(&s, 25000U);
    }
    const int on_before = s.on;

    step_until_on(&s, on_before, 100000U);
    CHECK(s.d.long_timeout);                                        /* с последнего фикса прошло больше минуты */
}

static void test_slow_windows_always_power_off(void)
{
    sim_t s;

    /* Непрерывного режима нет (7.8b убран): сколько бы подряд ни было медленных окон (9 с из 15, тяжёлых по меркам
     * 7.8b), после каждого принятого фикса приёмник выключается, и следующее включение идёт по сроку. */
    sim_init(&s, cfg_test(), 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    for (int i = 0; i < 8; i++) {
        const int on_before = s.on;

        step(&s, 9000U);
        good_epoch(&s);
        step(&s, 100U);
        CHECK(s.off == i + 1 && !s.powered && s.d.state == PURRGO_GNSS_DUTY_OFF);
        step_until_on(&s, on_before, 60000U);
        CHECK(s.on == on_before + 1 && s.d.state == PURRGO_GNSS_DUTY_SEARCH);
    }
}

static void test_time_wraparound(void)
{
    sim_t s;
    const uint32_t t0 = UINT32_MAX - 7000U;                         /* счётчик переполнится на седьмой секунде */

    sim_init(&s, cfg_test(), t0);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    step(&s, 12000U);                                               /* переполнение внутри ожидания фикса */
    CHECK(s.off == 0);
    good_epoch(&s);
    step(&s, 100U);
    CHECK(s.off == 1);
    const int on_before = s.on;
    const uint32_t wait = purrgo_gnss_duty_wait_ms(&s.d, s.now);

    CHECK(wait >= 2000U && wait <= 3100U);                          /* 15 с - 12,1 с */
    step_until_on(&s, on_before, 20000U);
    CHECK(s.on == on_before + 1);
    step(&s, 25000U);                                               /* и промах после переполнения */
    CHECK(s.d.misses == 1U);
}

static void test_fix_timeout_ms(void)
{
    sim_t s;

    sim_init(&s, cfg_test(), 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    CHECK(purrgo_gnss_duty_fix_timeout_ms(&s.d) == 15000U + 25000U + 10000U);
    step(&s, 25000U);                                               /* промах, пауза 30 с */
    CHECK(purrgo_gnss_duty_fix_timeout_ms(&s.d) == 30000U + 25000U + 10000U);
    for (int i = 0; i < 3; i++) {                                   /* пауза растёт до 240 с */
        const int on_before = s.on;

        step_until_on(&s, on_before, 400000U);
        step(&s, 25000U);
    }
    CHECK(purrgo_gnss_duty_fix_timeout_ms(&s.d) == 240000U + 25000U + 10000U);
    sim_t c;

    sim_init(&c, cfg_test(), 0U);
    purrgo_gnss_duty_start(&c.d, c.now, &c.in, false);              /* холодный старт: срок включает 90 с */
    CHECK(purrgo_gnss_duty_fix_timeout_ms(&c.d) == 15000U + 90000U + 10000U);
}

static void test_stop(void)
{
    sim_t s;

    sim_init(&s, cfg_test(), 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    purrgo_gnss_duty_stop(&s.d);
    CHECK(s.d.state == PURRGO_GNSS_DUTY_STOPPED);
    CHECK(purrgo_gnss_duty_wait_ms(&s.d, s.now) == UINT32_MAX);
    const int on = s.on, off = s.off;

    good_epoch(&s);
    step(&s, 60000U);
    CHECK(s.on == on && s.off == off);                              /* остановленный автомат приёмник не трогает */
}

static void test_null_arguments(void)
{
    purrgo_gnss_duty_tick(NULL, 0U, NULL);
    purrgo_gnss_duty_stop(NULL);
    purrgo_gnss_duty_start(NULL, 0U, NULL, true);
    CHECK(purrgo_gnss_duty_wait_ms(NULL, 0U) == UINT32_MAX);
    CHECK(purrgo_gnss_duty_fix_timeout_ms(NULL) > 0U);

    sim_t s;

    sim_init(&s, cfg_test(), 0U);
    purrgo_gnss_duty_start(&s.d, s.now, NULL, true);                /* без решения приёмника: ничего не падает */
    purrgo_gnss_duty_tick(&s.d, 100U, NULL);
    CHECK(s.d.state == PURRGO_GNSS_DUTY_SEARCH);

    purrgo_gnss_duty_t bare;                                         /* без ops: действия пропускаются */

    purrgo_gnss_duty_init(&bare, NULL, NULL, NULL);
    purrgo_gnss_duty_start(&bare, 0U, NULL, true);
    purrgo_gnss_duty_tick(&bare, 30000U, NULL);
    CHECK(bare.state == PURRGO_GNSS_DUTY_OFF);
}


/* ------------------------------ шаг 7.8: отличия от старого проекта ---------------------------------------- */

static void test_bbr_lost_makes_window_cold(void)
{
    sim_t s;

    /* Старт горячий (фикс был), PVT идёт, но через 3 с выясняется, что конфигурация в BBR потеряна (RESENT). */
    sim_init(&s, cfg_test(), 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    CHECK(!s.d.long_timeout && s.d.cold_why == NULL);
    CHECK(purrgo_gnss_duty_take_events(&s.d) == PURRGO_GNSS_DUTY_EV_ON);
    step(&s, 3000U);
    CHECK(!s.d.long_timeout);
    s.in.bbr_lost = true;                                           /* признак приходит вне эпох: решения ещё нет */
    step(&s, 100U);
    CHECK(s.d.long_timeout);
    CHECK(s.d.cold_why != NULL && strcmp(s.d.cold_why, "BBR lost") == 0);
    CHECK(purrgo_gnss_duty_take_events(&s.d) == PURRGO_GNSS_DUTY_EV_COLD);
    CHECK(purrgo_gnss_duty_wait_ms(&s.d, s.now) > 85000U);          /* срок 90 с вместо 25 */
    step(&s, 40000U);
    CHECK(s.off == 0);                                              /* горячий срок прошёл, окно живёт */
    CHECK(purrgo_gnss_duty_take_events(&s.d) == 0U);                /* событие приходит один раз */
    good_epoch(&s);
    step(&s, 100U);
    CHECK(s.off == 1 && s.d.misses == 0U);

    /* Следующее окно: BBR цел, фикс свежий - снова горячее. */
    s.in.bbr_lost = false;
    step_until_on(&s, 1, 30000U);
    CHECK(s.on == 2 && !s.d.long_timeout);
}

static void test_bbr_lost_window_without_fix_grows_cold_window(void)
{
    sim_t s;

    /* BBR потерян, фикса нет: окно холодное, и после промаха следующее (тоже холодное, фикс не получен) растёт. */
    sim_init(&s, cfg_test(), 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    s.in.bbr_lost = true;
    step(&s, 91000U);
    CHECK(s.off == 1 && s.d.misses == 1U);
    CHECK(s.d.why != NULL && strcmp(s.d.why, "cold timeout") == 0);
    s.in.bbr_lost = false;
    step_until_on(&s, 1, 40000U);
    CHECK(s.on == 2);
    /* Фикс последний раз принимали давно только если cold_age прошёл; здесь have_fix = true и возраст мал:
     * окно горячее, 25 с. Холодным его делает только bbr_lost, который приёмник выставит снова. */
    CHECK(!s.d.long_timeout);
    s.in.bbr_lost = true;
    step(&s, 100U);
    CHECK(s.d.long_timeout);
    CHECK(purrgo_gnss_duty_search_limit_ms(&s.d) == 150000U);       /* 90 + 60 после одного промаха подряд */
}

static void test_window_length_is_reported(void)
{
    sim_t s;

    /* Первый годный фикс на 3 с (быстрый), но точность 80 м: ждём до 6 с. Окно 6.1 с. */
    sim_init(&s, cfg_test(), 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    for (int i = 0; i < 4; i++) {
        const int on_before = s.on;

        step(&s, 3000U);
        epoch(&s, true, 3U, true, 80000U);
        step(&s, 3100U);
        CHECK(s.off == i + 1);                                      /* принят по истечении ожидания */
        CHECK(s.d.last_ttf_ms >= 3000U && s.d.last_ttf_ms <= 3200U);
        CHECK(s.d.last_on_ms >= 6000U && s.d.last_on_ms <= 6300U);
        CHECK(s.d.last_hacc_mm == 80000U);
        step_until_on(&s, on_before, 60000U);
    }
    CHECK(s.d.state == PURRGO_GNSS_DUTY_SEARCH);

    /* Фикс на 6 с и ещё 3 с ожидания точности: окно 9.1 с. */
    sim_t t;

    sim_init(&t, cfg_test(), 0U);
    purrgo_gnss_duty_start(&t.d, t.now, &t.in, true);
    step(&t, 6000U);
    epoch(&t, true, 3U, true, 80000U);
    step(&t, 3100U);
    CHECK(t.d.last_ttf_ms < 6200U && t.d.last_on_ms > 9000U);

    sim_t u;

    sim_init(&u, cfg_test(), 0U);
    purrgo_gnss_duty_start(&u.d, u.now, &u.in, true);
    step(&u, 9000U);
    good_epoch(&u);
    step(&u, 100U);
    CHECK(u.d.last_ttf_ms > 8000U);

    /* Окно ровно 7.5 с: время работы считается от включения до выключения. */
    sim_t v;

    sim_init(&v, cfg_test(), 0U);
    purrgo_gnss_duty_start(&v.d, v.now, &v.in, true);
    step(&v, 7400U);
    good_epoch(&v);
    step(&v, 100U);
    CHECK(v.d.last_on_ms == 7500U);
}

static void test_events_and_reasons(void)
{
    sim_t s;

    sim_init(&s, cfg_test(), 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, false);
    CHECK(s.d.long_timeout && s.d.cold_why != NULL && strcmp(s.d.cold_why, "no fix yet") == 0);
    CHECK(purrgo_gnss_duty_take_events(&s.d) == PURRGO_GNSS_DUTY_EV_ON);
    CHECK(purrgo_gnss_duty_take_events(&s.d) == 0U);                /* забранное сброшено */

    step(&s, 91000U);                                               /* холодный таймаут */
    CHECK(purrgo_gnss_duty_take_events(&s.d) == PURRGO_GNSS_DUTY_EV_MISS);
    CHECK(strcmp(s.d.why, "cold timeout") == 0);
    step_until_on(&s, 1, 40000U);
    CHECK(purrgo_gnss_duty_take_events(&s.d) == PURRGO_GNSS_DUTY_EV_ON);

    good_epoch(&s);
    step(&s, 100U);
    CHECK(purrgo_gnss_duty_take_events(&s.d) == PURRGO_GNSS_DUTY_EV_ACCEPT);
    CHECK(strcmp(s.d.why, "fix") == 0 && s.d.last_hacc_mm == 5000U);

    /* Время неизвестно: событие COLD из эпохи. */
    sim_t u;

    sim_init(&u, cfg_test(), 0U);
    purrgo_gnss_duty_start(&u.d, u.now, &u.in, true);
    (void)purrgo_gnss_duty_take_events(&u.d);
    epoch(&u, false, 1U, false, 0xFFFFFFFFU);
    step(&u, 100U);
    CHECK(purrgo_gnss_duty_take_events(&u.d) == PURRGO_GNSS_DUTY_EV_COLD);
    CHECK(strcmp(u.d.cold_why, "receiver does not know the time") == 0);

    /* Принятие по истечении ожидания точности: другая причина. */
    sim_t h;

    sim_init(&h, cfg_test(), 0U);
    purrgo_gnss_duty_start(&h.d, h.now, &h.in, true);
    epoch(&h, true, 3U, true, 80000U);
    step(&h, 3300U);
    CHECK(h.off == 1 && strcmp(h.d.why, "accuracy not reached") == 0);
}

static void test_miss_pause_zero_falls_back_to_period(void)
{
    sim_t s;
    purrgo_gnss_duty_cfg_t c = cfg_test();

    c.miss_pause_ms = 0U;                                           /* как в старом проекте: лестница от периода */
    sim_init(&s, c, 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    step(&s, 25000U);
    const uint32_t w1 = purrgo_gnss_duty_wait_ms(&s.d, s.now);

    CHECK(w1 <= 15000U && w1 + 200U >= 15000U);
    step_until_on(&s, 1, 60000U);
    step(&s, 25000U);
    const uint32_t w2 = purrgo_gnss_duty_wait_ms(&s.d, s.now);

    CHECK(w2 <= 30000U && w2 + 200U >= 30000U);
}

static void test_backoff_never_below_miss_pause(void)
{
    sim_t s;
    purrgo_gnss_duty_cfg_t c = cfg_test();

    c.backoff_max_ms = 10000U;                                      /* предел меньше начальной паузы: действует начальная */
    sim_init(&s, c, 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    step(&s, 25000U);
    const uint32_t w = purrgo_gnss_duty_wait_ms(&s.d, s.now);

    CHECK(w <= 30000U && w + 200U >= 30000U);
}

static void test_cold_window_after_miss_is_cold_again(void)
{
    sim_t s;

    /* Плохое небо: после промаха горячего окна фикс всё ещё "свежий", но если за cold_age ни одного нового фикса не
     * было, следующее окно холодное, а счёт промахов подряд растит и его. */
    purrgo_gnss_duty_cfg_t c = cfg_test();

    c.cold_age_ms = 100000U;
    sim_init(&s, c, 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    good_epoch(&s);
    step(&s, 100U);
    CHECK(s.off == 1);
    while (!s.d.long_timeout && s.now < 2000000U) {
        const int on_before = s.on;

        step_until_on(&s, on_before, 700000U);
        if (s.d.long_timeout) {
            break;
        }
        step(&s, 25000U);
    }
    CHECK(s.d.long_timeout);
    CHECK(s.d.cold_why != NULL && strcmp(s.d.cold_why, "last fix is old") == 0);
    CHECK(purrgo_gnss_duty_search_limit_ms(&s.d) >= 90000U);
}


/* ------------------------------------------------------------------------------------------------------------- */
/* Период и порог точности от скорости                                                                           */
/* ------------------------------------------------------------------------------------------------------------- */

static purrgo_gnss_duty_cfg_t cfg_adapt(void)
{
    purrgo_gnss_duty_cfg_t c = cfg_test();

    c.spacing_mm = 80000U;
    c.period_min_ms = 10000U;
    c.period_max_ms = 30000U;
    c.still_mm_s = 500U;
    c.accept_hacc_max_mm = 80000U;
    c.accept_hacc_pct = 60U;
    return c;
}

static void with_speed(sim_t *s, uint32_t mm_s)
{
    s->in.speed_valid = true;
    s->in.speed_mm_s = mm_s;
}

/* Окно с принятым горячим фиксом на скорости mm_s: поиск 3 с, затем годное решение. */
static void accept_at_speed(sim_t *s, uint32_t mm_s)
{
    step(s, 3000U);
    good_epoch(s);
    with_speed(s, mm_s);
    step(s, 100U);
}

static void test_adapt_defaults_from_macros(void)
{
    purrgo_gnss_duty_cfg_t c;

    purrgo_gnss_duty_cfg_default(&c);
    CHECK(c.spacing_mm == (uint32_t)PURRGO_GNSS_TRACK_SPACING_M * 1000U);
    CHECK(c.period_min_ms == (uint32_t)PURRGO_GNSS_TRACK_PERIOD_MIN_S * 1000U);
    CHECK(c.period_max_ms == (uint32_t)PURRGO_GNSS_TRACK_PERIOD_MAX_S * 1000U);
    CHECK(c.still_mm_s == (uint32_t)PURRGO_GNSS_TRACK_STILL_MM_S);
    CHECK(c.accept_hacc_max_mm == (uint32_t)PURRGO_GNSS_DUTY_ACCEPT_HACC_MAX_M * 1000U);
    CHECK(c.accept_hacc_pct == (uint8_t)PURRGO_GNSS_DUTY_ACCEPT_HACC_PCT);
    CHECK(c.period_min_ms <= c.period_max_ms && c.accept_hacc_mm <= c.accept_hacc_max_mm);
}

static void test_adapt_bicycle(void)
{
    sim_t s;

    /* 20 км/ч (5556 мм/с): период = 80 м / 5.556 м/с = 14.4 с, порог = 60 % от 80 м = 48 м. */
    sim_init(&s, cfg_adapt(), 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    CHECK(s.d.period_cur_ms == 15000U && s.d.accept_hacc_cur_mm == 30000U);   /* до первой скорости - прежние */
    accept_at_speed(&s, 5556U);
    CHECK(s.off == 1);
    CHECK(s.d.period_cur_ms >= 14390U && s.d.period_cur_ms <= 14400U);
    CHECK(s.d.accept_hacc_cur_mm >= 47900U && s.d.accept_hacc_cur_mm <= 48000U);
    /* Пауза = период минус время работы (3.1 с). */
    CHECK(purrgo_gnss_duty_wait_ms(&s.d, s.now) >= 11280U && purrgo_gnss_duty_wait_ms(&s.d, s.now) <= 11300U);
}

static void test_adapt_limits(void)
{
    sim_t w, c, t;

    /* Пешком 1.4 м/с: 57 с обрезается до 30 с, 60 % от 42 м = 25 м, но не лучше нижнего предела 30 м. */
    sim_init(&w, cfg_adapt(), 0U);
    purrgo_gnss_duty_start(&w.d, w.now, &w.in, true);
    accept_at_speed(&w, 1400U);
    CHECK(w.d.period_cur_ms == 30000U && w.d.accept_hacc_cur_mm == 30000U);

    /* Автомобиль 25 м/с: 3.2 с поднимается до 10 с, 60 % от 250 м = 150 м обрезается до 80 м. */
    sim_init(&c, cfg_adapt(), 0U);
    purrgo_gnss_duty_start(&c.d, c.now, &c.in, true);
    accept_at_speed(&c, 25000U);
    CHECK(c.d.period_cur_ms == 10000U && c.d.accept_hacc_cur_mm == 80000U);

    /* Стоянка (шум допплера 0.2 м/с): максимальный период, минимальный порог. */
    sim_init(&t, cfg_adapt(), 0U);
    purrgo_gnss_duty_start(&t.d, t.now, &t.in, true);
    accept_at_speed(&t, 200U);
    CHECK(t.d.period_cur_ms == 30000U && t.d.accept_hacc_cur_mm == 30000U);
    CHECK(purrgo_gnss_duty_wait_ms(&t.d, t.now) >= 26800U && purrgo_gnss_duty_wait_ms(&t.d, t.now) <= 26900U);
}

static void test_adapt_off_when_spacing_zero(void)
{
    sim_t s;

    sim_init(&s, cfg_test(), 0U);   /* spacing_mm = 0 */
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    accept_at_speed(&s, 5556U);
    CHECK(s.off == 1);
    CHECK(s.d.period_cur_ms == 15000U && s.d.accept_hacc_cur_mm == 30000U && !s.d.have_speed);
}

static void test_adapt_speed_needs_valid_flag(void)
{
    sim_t s;

    /* Решение без достоверной скорости (best available): период и порог остаются прежними. */
    sim_init(&s, cfg_adapt(), 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    accept_at_speed(&s, 25000U);                      /* период 10 с, порог 80 м */
    CHECK(s.d.period_cur_ms == 10000U);
    step_until_on(&s, s.on, 20000U);
    step(&s, 3000U);
    good_epoch(&s);
    s.in.speed_valid = false;
    s.in.speed_mm_s = 1U;                              /* мусор, учитываться не должен */
    step(&s, 100U);
    CHECK(s.off == 2);
    CHECK(s.d.period_cur_ms == 10000U && s.d.accept_hacc_cur_mm == 80000U && s.d.speed_mm_s == 25000U);
}

static void test_adapt_speed_smoothing(void)
{
    sim_t s;

    /* Скорость сглаживается вдвое с предыдущей: 5.0 м/с, затем 10 м/с даёт 7.5 м/с (период 10.7 с). */
    sim_init(&s, cfg_adapt(), 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    accept_at_speed(&s, 5000U);
    CHECK(s.d.speed_mm_s == 5000U);
    step_until_on(&s, s.on, 40000U);
    accept_at_speed(&s, 10000U);
    CHECK(s.off == 2);
    CHECK(s.d.speed_mm_s == 7500U);
    CHECK(s.d.period_cur_ms >= 10660U && s.d.period_cur_ms <= 10670U);
}

static void test_adapt_miss_resets_smoothing(void)
{
    sim_t s;

    sim_init(&s, cfg_adapt(), 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    accept_at_speed(&s, 25000U);
    CHECK(s.d.have_speed);
    step_until_on(&s, s.on, 40000U);
    step(&s, 26000U);                                  /* таймаут горячего окна: промах */
    CHECK(s.d.misses == 1 && !s.d.have_speed);
    step_until_on(&s, s.on, 40000U);
    accept_at_speed(&s, 1400U);                        /* не усредняется с устаревшими 25 м/с */
    CHECK(s.d.speed_mm_s == 1400U && s.d.period_cur_ms == 30000U);
}

static void test_adapt_threshold_decides_hold(void)
{
    sim_t a, f;

    /* hAcc 40 м: при адаптации на 20 км/ч порог 48 м, окно заканчивается сразу; при фиксированных 30 м ждёт HOLD. */
    sim_init(&a, cfg_adapt(), 0U);
    purrgo_gnss_duty_start(&a.d, a.now, &a.in, true);
    accept_at_speed(&a, 5556U);
    step_until_on(&a, a.on, 20000U);
    step(&a, 2000U);
    epoch(&a, true, 3U, true, 40000U);
    with_speed(&a, 5556U);
    step(&a, 100U);
    CHECK(a.off == 2 && a.d.state == PURRGO_GNSS_DUTY_OFF);

    sim_init(&f, cfg_test(), 0U);
    purrgo_gnss_duty_start(&f.d, f.now, &f.in, true);
    accept_at_speed(&f, 5556U);
    step_until_on(&f, f.on, 20000U);
    step(&f, 2000U);
    epoch(&f, true, 3U, true, 40000U);
    with_speed(&f, 5556U);
    step(&f, 100U);
    CHECK(f.off == 1 && f.d.state == PURRGO_GNSS_DUTY_HOLD);
}

static void test_adapt_fix_timeout_follows_period(void)
{
    sim_t s;

    /* Срок молчания приёмника = последняя пауза + ожидание + запас: с длинным периодом он растёт. */
    sim_init(&s, cfg_adapt(), 0U);
    purrgo_gnss_duty_start(&s.d, s.now, &s.in, true);
    accept_at_speed(&s, 200U);                         /* стоим: период 30 с, пауза 26.9 с */
    CHECK(purrgo_gnss_duty_fix_timeout_ms(&s.d) == 26900U + 25000U + 10000U);
}

int main(void)
{
    test_cfg_default_from_macros();
    test_adapt_defaults_from_macros();
    test_adapt_bicycle();
    test_adapt_limits();
    test_adapt_off_when_spacing_zero();
    test_adapt_speed_needs_valid_flag();
    test_adapt_speed_smoothing();
    test_adapt_miss_resets_smoothing();
    test_adapt_threshold_decides_hold();
    test_adapt_fix_timeout_follows_period();
    test_start_powers_on();
    test_fix_accepted_and_period();
    test_pause_not_below_minimum();
    test_stale_solution_is_ignored();
    test_fix_type_and_validity_required();
    test_hold_waits_for_accuracy();
    test_hold_gives_up_after_hold_ms();
    test_hold_without_accuracy_info();
    test_hold_disabled();
    test_miss_backoff_ladder();
    test_timeout_does_not_grow_after_misses();
    test_success_restores_period();
    test_cold_when_time_unknown();
    test_cold_window_grows();
    test_cold_step_zero_keeps_window();
    test_time_known_keeps_hot_timeout();
    test_time_known_later_does_not_shrink_cold_timeout();
    test_cold_after_old_fix();
    test_time_wraparound();
    test_fix_timeout_ms();
    test_stop();
    test_null_arguments();
    test_bbr_lost_makes_window_cold();
    test_bbr_lost_window_without_fix_grows_cold_window();
    test_best_available_fix();
    test_best_available_limits();
    test_slow_windows_always_power_off();
    test_window_length_is_reported();
    test_events_and_reasons();
    test_miss_pause_zero_falls_back_to_period();
    test_backoff_never_below_miss_pause();
    test_cold_window_after_miss_is_cold_again();
    printf("gnss_duty_test: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
