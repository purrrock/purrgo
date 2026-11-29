/*
 * Политика отказов узлов (purrgo/hw_health.h):
 *   - SD: серия сбоев монтирования (раз в 10 с) за окно либо эпизод дольше минуты - DEAD;
 *   - GNSS: одно сообщение за эпизод, поэтому решает длительность эпизода (2 минуты);
 *   - DISPLAY: повторы обновления панели за окно - DEAD, восстановления нет;
 *   - единичный сбой, после которого узел заработал, отказом не считается;
 *   - просадка питания: сбои этого времени не засчитываются;
 *   - проба раз в 10 минут (SD, GNSS): успех (узел сообщил "исправен") - OK, сбой или молчание до
 *     таймаута - снова DEAD, следующая проба через 10 минут;
 *   - наборы исправных узлов и режимы (трекер: GNSS + SD, навигация: GNSS + дисплей, карты и книги:
 *     SD + дисплей), останов, когда режимов не осталось.
 */
#include <stdio.h>
#include <string.h>
#include "purrgo/hw_health.h"
#include "test_common.h"

static uint32_t g_now;
uint32_t purrgo_system_time_ms(void) { return g_now; }

static purrgo_hw_health_events_t g_ev;

static void fresh(void)
{
    purrgo_hw_fault_reset();
    g_now = 1000000;
    purrgo_hw_health_reset(g_now);
    memset(&g_ev, 0, sizeof g_ev);
}

/* Один вызов сервиса через ms миллисекунд. */
static void step(uint32_t ms, bool blocked)
{
    g_now += ms;
    purrgo_hw_health_service(g_now, blocked, &g_ev);
}

static void test_single_fault_is_not_death(void)
{
    fresh();
    purrgo_hw_fault(PURRGO_HWF_SD, "mount error");
    step(1000, false);
    CHECK(!purrgo_hw_dead(PURRGO_HWF_SD));
    purrgo_hw_fault_clear(PURRGO_HWF_SD);
    for (int i = 0; i < 20; i++) { step(10000, false); }
    CHECK(purrgo_hw_health_state(PURRGO_HWF_SD) == PURRGO_HEALTH_OK);
    CHECK(g_ev.died == 0);
}

static void test_sd_retries_lead_to_dead(void)
{
    fresh();
    /* Монтирование не удаётся: сообщение каждые 10 с. */
    for (int i = 0; i < 3; i++) {
        purrgo_hw_fault(PURRGO_HWF_SD, "mount error 13");
        step(10000, false);
        CHECK(!purrgo_hw_dead(PURRGO_HWF_SD));
    }
    purrgo_hw_fault(PURRGO_HWF_SD, "mount error 13");
    step(10000, false);
    CHECK(purrgo_hw_dead(PURRGO_HWF_SD));
    CHECK((g_ev.died & (1u << PURRGO_HWF_SD)) != 0);
    CHECK(purrgo_hw_dead_mask() == (1u << PURRGO_HWF_SD));
    /* Остальные узлы не затронуты. */
    CHECK(!purrgo_hw_dead(PURRGO_HWF_GNSS));
    CHECK(!purrgo_hw_dead(PURRGO_HWF_DISPLAY));
    /* Событие died приходит один раз. */
    step(1000, false);
    CHECK(g_ev.died == 0);
}

static void test_flapping_counts(void)
{
    fresh();
    /* Узел то ломается, то оживает: четыре сбоя за окно - DEAD, хотя эпизод каждый раз заканчивался. */
    for (int i = 0; i < 3; i++) {
        purrgo_hw_fault(PURRGO_HWF_SD, "io error");
        step(5000, false);
        purrgo_hw_fault_clear(PURRGO_HWF_SD);
        step(5000, false);
        CHECK(!purrgo_hw_dead(PURRGO_HWF_SD));
    }
    purrgo_hw_fault(PURRGO_HWF_SD, "io error");
    step(1000, false);
    CHECK(purrgo_hw_dead(PURRGO_HWF_SD));
}

static void test_old_faults_expire(void)
{
    fresh();
    for (int i = 0; i < 3; i++) {
        purrgo_hw_fault(PURRGO_HWF_SD, "io error");
        step(1000, false);
        purrgo_hw_fault_clear(PURRGO_HWF_SD);
    }
    step(200000, false);   /* окно 120 с прошло */
    purrgo_hw_fault(PURRGO_HWF_SD, "io error");
    step(1000, false);
    CHECK(!purrgo_hw_dead(PURRGO_HWF_SD));
}

static void test_gnss_episode_duration(void)
{
    fresh();
    purrgo_hw_fault(PURRGO_HWF_GNSS, "module sends no data");   /* одно сообщение за эпизод */
    step(1000, false);
    for (int i = 0; i < 11; i++) { step(10000, false); }
    CHECK(!purrgo_hw_dead(PURRGO_HWF_GNSS));      /* ~111 с */
    for (int i = 0; i < 2; i++) { step(10000, false); }
    CHECK(purrgo_hw_dead(PURRGO_HWF_GNSS));       /* больше 120 с без выздоровления */
    CHECK((g_ev.died & (1u << PURRGO_HWF_GNSS)) != 0 || purrgo_hw_dead(PURRGO_HWF_GNSS));
}

static void test_gnss_recovers_before_deadline(void)
{
    fresh();
    purrgo_hw_fault(PURRGO_HWF_GNSS, "module sends no data");
    step(1000, false);
    for (int i = 0; i < 8; i++) { step(10000, false); }
    purrgo_hw_fault_clear(PURRGO_HWF_GNSS);        /* пошли данные */
    for (int i = 0; i < 30; i++) { step(10000, false); }
    CHECK(!purrgo_hw_dead(PURRGO_HWF_GNSS));
}

static void test_supply_blocked_is_not_a_fault(void)
{
    fresh();
    for (int i = 0; i < 10; i++) {
        purrgo_hw_fault(PURRGO_HWF_SD, "io error (VDD sag)");
        step(5000, true);
    }
    CHECK(!purrgo_hw_dead(PURRGO_HWF_SD));
    /* Эпизод, начатый при просадке, после её конца отсчитывается с нуля. */
    step(30000, false);
    CHECK(!purrgo_hw_dead(PURRGO_HWF_SD));
    step(70000, false);
    CHECK(purrgo_hw_dead(PURRGO_HWF_SD));   /* эпизод по-прежнему не закрыт и теперь длится дольше минуты */
}

static void test_display_dead_no_recovery(void)
{
    fresh();
    for (int i = 0; i < 4; i++) {
        purrgo_hw_fault(PURRGO_HWF_DISPLAY, "op failed");
        step(2000, false);
    }
    CHECK(purrgo_hw_dead(PURRGO_HWF_DISPLAY));
    /* Сколько ни жди, проба не начинается. */
    for (int i = 0; i < 100; i++) {
        step(60000, false);
        CHECK(g_ev.probe_started == 0);
    }
    CHECK(purrgo_hw_dead(PURRGO_HWF_DISPLAY));
}

static void kill_sd(void)
{
    for (int i = 0; i < 4; i++) {
        purrgo_hw_fault(PURRGO_HWF_SD, "mount error");
        step(10000, false);
    }
}

static void test_probe_success(void)
{
    fresh();
    kill_sd();
    CHECK(purrgo_hw_dead(PURRGO_HWF_SD));

    step(PURRGO_HW_RECOVER_PERIOD_MS - 20000, false);
    CHECK(g_ev.probe_started == 0);
    step(30000, false);
    CHECK((g_ev.probe_started & (1u << PURRGO_HWF_SD)) != 0);
    CHECK(purrgo_hw_health_state(PURRGO_HWF_SD) == PURRGO_HEALTH_PROBING);
    CHECK(!purrgo_hw_dead(PURRGO_HWF_SD));        /* во время пробы узел считается работающим */

    purrgo_hw_fault_clear(PURRGO_HWF_SD);          /* карта смонтирована */
    step(1000, false);
    CHECK((g_ev.recovered & (1u << PURRGO_HWF_SD)) != 0);
    CHECK(purrgo_hw_health_state(PURRGO_HWF_SD) == PURRGO_HEALTH_OK);
    /* История сбоев забыта: один новый сбой не убивает сразу. */
    purrgo_hw_fault(PURRGO_HWF_SD, "io error");
    step(1000, false);
    CHECK(!purrgo_hw_dead(PURRGO_HWF_SD));
}

static void test_probe_failure_by_fault(void)
{
    fresh();
    kill_sd();
    step(PURRGO_HW_RECOVER_PERIOD_MS, false);
    CHECK((g_ev.probe_started & (1u << PURRGO_HWF_SD)) != 0);

    purrgo_hw_fault(PURRGO_HWF_SD, "mount error");  /* проба не удалась */
    step(1000, false);
    CHECK((g_ev.probe_failed & (1u << PURRGO_HWF_SD)) != 0);
    CHECK(purrgo_hw_dead(PURRGO_HWF_SD));
    CHECK(g_ev.died == 0);                          /* звук о гибели повторно не нужен */

    /* Следующая проба снова через 10 минут. */
    step(PURRGO_HW_RECOVER_PERIOD_MS - 5000, false);
    CHECK(g_ev.probe_started == 0);
    step(10000, false);
    CHECK((g_ev.probe_started & (1u << PURRGO_HWF_SD)) != 0);
}

static void test_probe_failure_by_silence(void)
{
    fresh();
    for (int i = 0; i < 20; i++) { if (i == 0) { purrgo_hw_fault(PURRGO_HWF_GNSS, "no data"); } step(10000, false); }
    CHECK(purrgo_hw_dead(PURRGO_HWF_GNSS));
    step(PURRGO_HW_RECOVER_PERIOD_MS, false);
    CHECK((g_ev.probe_started & (1u << PURRGO_HWF_GNSS)) != 0);
    /* Модуль молчит, новых сообщений нет (эпизод ещё помечен): ждём таймаут пробы. */
    for (int i = 0; i < 5; i++) { step(10000, false); CHECK(g_ev.probe_failed == 0); }
    step(20000, false);
    CHECK((g_ev.probe_failed & (1u << PURRGO_HWF_GNSS)) != 0);
    CHECK(purrgo_hw_dead(PURRGO_HWF_GNSS));
}

static void test_no_probe_under_supply_low(void)
{
    fresh();
    kill_sd();
    step(PURRGO_HW_RECOVER_PERIOD_MS, true);
    CHECK(g_ev.probe_started == 0);
    step(1000, false);
    CHECK((g_ev.probe_started & (1u << PURRGO_HWF_SD)) != 0);
}

static void test_counters_reset_by_tests_do_not_kill(void)
{
    fresh();
    for (int i = 0; i < 3; i++) { purrgo_hw_fault(PURRGO_HWF_SD, "x"); }
    purrgo_hw_fault_reset();   /* счётчики назад в ноль, а в health они помнятся */
    step(1000, false);
    CHECK(!purrgo_hw_dead(PURRGO_HWF_SD));
}

static void test_modes(void)
{
    fresh();
    CHECK(purrgo_hw_mode_available(PURRGO_MODE_TRACKER));
    CHECK(purrgo_hw_mode_available(PURRGO_MODE_NAV));
    CHECK(purrgo_hw_mode_available(PURRGO_MODE_MAP_BOOK));

    /* SD мертва: путевой компьютер работает, трекера и карт нет. */
    kill_sd();
    CHECK(!purrgo_hw_mode_available(PURRGO_MODE_TRACKER));
    CHECK(purrgo_hw_mode_available(PURRGO_MODE_NAV));
    CHECK(!purrgo_hw_mode_available(PURRGO_MODE_MAP_BOOK));
    CHECK(purrgo_hw_any_mode_available());

    /* GNSS мёртв: карты и книги. */
    fresh();
    purrgo_hw_fault(PURRGO_HWF_GNSS, "no data");
    for (int i = 0; i < 14; i++) { step(10000, false); }
    CHECK(purrgo_hw_dead(PURRGO_HWF_GNSS));
    CHECK(!purrgo_hw_mode_available(PURRGO_MODE_TRACKER));
    CHECK(!purrgo_hw_mode_available(PURRGO_MODE_NAV));
    CHECK(purrgo_hw_mode_available(PURRGO_MODE_MAP_BOOK));

    /* Дисплей мёртв: остаётся только трекер. */
    fresh();
    for (int i = 0; i < 4; i++) { purrgo_hw_fault(PURRGO_HWF_DISPLAY, "op"); step(2000, false); }
    CHECK(purrgo_hw_mode_available(PURRGO_MODE_TRACKER));
    CHECK(!purrgo_hw_mode_available(PURRGO_MODE_NAV));
    CHECK(!purrgo_hw_mode_available(PURRGO_MODE_MAP_BOOK));

    /* Дисплей и SD мертвы: ничего не остаётся. */
    for (int i = 0; i < 4; i++) { purrgo_hw_fault(PURRGO_HWF_SD, "m"); step(10000, false); }
    CHECK(!purrgo_hw_any_mode_available());

    CHECK(!purrgo_hw_mode_available(PURRGO_MODE_COUNT));
    CHECK(!purrgo_hw_dead(PURRGO_HWF_BATTERY));
    CHECK(!purrgo_hw_dead(PURRGO_HWF_SYSTEM));
}

int main(void)
{
    test_single_fault_is_not_death();
    test_sd_retries_lead_to_dead();
    test_flapping_counts();
    test_old_faults_expire();
    test_gnss_episode_duration();
    test_gnss_recovers_before_deadline();
    test_supply_blocked_is_not_a_fault();
    test_display_dead_no_recovery();
    test_probe_success();
    test_probe_failure_by_fault();
    test_probe_failure_by_silence();
    test_no_probe_under_supply_low();
    test_counters_reset_by_tests_do_not_kill();
    test_modes();
    return test_finish("test_hw_health");
}
