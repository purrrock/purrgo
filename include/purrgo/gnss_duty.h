/*
 * Шаг 7.8: политика окон GNSS (автомат без привязки к железу).
 *
 * Правила выведены из замеров purrgostm32 (docs/gnss-duty.md). Автомат не знает ни HAL, ни лога, ни приёмника: решает, когда включить GNSS, когда принять фикс и выключить, как долго
 * ждать и как растить паузы при отсутствии сигнала. Действия выполняют функции ops (на плате: purrgo_gnss_power_on/off
 * (на плате это purrgo_gnss_restart_profile()/purrgo_gnss_power_off()), время и решение приёмника приходят параметрами, поэтому логика проверяется
 * host-тестом: tests/host/test_gnss_duty.c.
 *
 * Состояния:
 *   OFF     приёмник выключен, ждём срока следующего включения;
 *   SEARCH  включён, ждём фикс (таймаут: горячий PURRGO_GNSS_DUTY_FIX_TIMEOUT_S, холодный _COLD_TIMEOUT_S);
 *   HOLD    фикс получен, ждём точность не хуже PURRGO_GNSS_DUTY_ACCEPT_HACC_M, но не дольше _HOLD_MS.
 *
 * Приёмник после окна выключается всегда: непрерывного режима (PSMCT) нет. Он проверялся на шаге 7.8b и убран
 * (docs/gnss-duty.md, п. 5): на том же небе в среднем 22 мА против 15 мА у окон, экономия PSMCT есть только в состоянии `opt`.
 *
 * Критерий фикса: новое решение (растёт fix_seq), gnssFixOK, тип не хуже _MIN_FIX_TYPE (по умолчанию 2D), hAcc не хуже
 * _ACCEPT_HACC_M. Если фикс есть, а точность хуже, ждём лучшего до _HOLD_MS, потом принимается любой.
 *
 * Лучший доступный фикс (7.8b): решение без gnssFixOK, но с типом не хуже _MIN_FIX_TYPE и hAcc не хуже
 * _BEST_HACC_M тоже считается фиксом: окно переходит в HOLD (ждёт годное решение до _HOLD_MS) и принимается, если
 * gnssFixOK так и не появился (причина "best available"). Иначе такие окна кончались промахом по таймауту: на
 * слабом небе 7.8b-1 два окна по 25 с при 3D, 5 спутниках и hAcc 35 м без результата. _BEST_HACC_M = 0 выключает.
 *
 * Скорость (PURRGO_GNSS_TRACK_SPACING_M != 0). Период и достаточная точность следуют за скоростью последнего принятого
 * фикса: период = расстояние между точками / скорость в пределах PERIOD_MIN_S..PERIOD_MAX_S (стоянка - максимум),
 * достаточная точность = PURRGO_GNSS_DUTY_ACCEPT_HACC_PCT % от расстояния между точками (скорость * период) в пределах
 * ACCEPT_HACC_M..ACCEPT_HACC_MAX_M. Новый период действует со следующей паузы, новый порог - со следующего окна.
 *
 * Паузы. После принятого фикса период между началами включений (period_cur_ms; без адаптации PURRGO_GNSS_TRACKER_PERIOD_S) (пауза = период минус время
 * работы, не меньше _MIN_PAUSE_S). После промаха (таймаут без фикса) пауза начинается с _MISS_PAUSE_S и удваивается
 * после каждого следующего промаха подряд до _BACKOFF_MAX_S (30, 60, 120, 240, 480, 600, 600 ... с). Первый принятый
 * фикс возвращает период. Горячий таймаут при промахах НЕ растёт: в горячем состоянии долгое ожидание означает
 * плохое небо и только тратит ток.
 *
 * Холодный старт (окно _COLD_TIMEOUT_S, растёт на _COLD_STEP_S после каждого промаха подряд до _COLD_TIMEOUT_MAX_S):
 *   - первое включение (фикса ещё не было);
 *   - последний фикс старше _COLD_AGE_S (эфемериды устарели);
 *   - приёмник сообщил, что не знает времени (BBR пуст);
 *   - конфигурация в BBR потеряна (in->bbr_lost, шаг 7.6: RESENT): вместе с ней пропали часы и эфемериды.
 * На слабом небе эфемериды набираются дольше короткого окна, а выключение обрывает приём недособранных подкадров,
 * поэтому серия одинаково коротких окон может не дать фикса никогда.
 */
#ifndef PURRGO_GNSS_DUTY_H
#define PURRGO_GNSS_DUTY_H

#include "purrgo/hardware_config.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Параметры политики (мс). purrgo_gnss_duty_cfg_default() берёт их из PURRGO_GNSS_DUTY_* и PURRGO_GNSS_TRACKER_PERIOD_S (gnss_hw_config.h). */
typedef struct
{
  uint32_t period_ms;          /* период между началами включений */
  uint32_t fix_timeout_ms;     /* ожидание фикса при горячем старте */
  uint32_t cold_timeout_ms;    /* то же при холодном старте */
  uint32_t cold_step_ms;       /* на сколько растёт холодное окно после каждого промаха подряд (0 - не растёт) */
  uint32_t cold_max_ms;        /* предел холодного окна */
  uint32_t cold_age_ms;        /* возраст фикса, после которого старт считается холодным */
  uint32_t hold_ms;            /* ожидание хорошей точности после первого фикса (0 - принять сразу) */
  uint32_t accept_hacc_mm;     /* достаточная точность hAcc, мм (при адаптации - нижний предел) */
  /* Адаптация к скорости (spacing_mm = 0 - выключена: период period_ms, порог accept_hacc_mm). */
  uint32_t spacing_mm;         /* желаемое расстояние между точками, мм */
  uint32_t period_min_ms;      /* пределы периода при адаптации */
  uint32_t period_max_ms;
  uint32_t still_mm_s;         /* скорость ниже этой - стоянка: период period_max_ms */
  uint32_t accept_hacc_max_mm; /* верхний предел достаточной точности при адаптации, мм */
  uint8_t  accept_hacc_pct;    /* доля расстояния между точками, %, считающаяся достаточной точностью */
  uint32_t best_hacc_mm;       /* решение без gnssFixOK с hAcc не хуже этого, мм, - лучший доступный (0 - не принимать) */
  uint32_t min_pause_ms;       /* наименьшая пауза с выключенным приёмником */
  uint32_t miss_pause_ms;      /* пауза после первого промаха (0 - взять period_ms); дальше удваивается */
  uint32_t backoff_max_ms;     /* предел паузы после промахов */
  uint8_t  min_fix_type;       /* 2 - 2D, 3 - 3D */
} purrgo_gnss_duty_cfg_t;

/* Действия над приёмником (ctx - пользовательский указатель). Могут блокировать. */
typedef struct
{
  void (*power_on)(void *ctx);           /* включить приёмник и начать окно приёма */
  void (*power_off)(void *ctx);          /* закончить окно приёма и выключить приёмник; причина - d->why */
} purrgo_gnss_duty_ops_t;

/* Что известно о решении приёмника на момент вызова (заполняет вызывающий). */
typedef struct
{
  uint32_t fix_seq;    /* растёт на каждое новое решение (NAV-PVT); между окнами не уменьшается */
  bool valid;          /* решение с фиксом (gnssFixOK) */
  bool time_valid;     /* приёмник знает дату и время */
  uint8_t fix_type;    /* 2 - 2D, 3 - 3D, 1 - нет фикса, 0 - тип не передан */
  bool acc_valid;      /* hacc_mm достоверна */
  uint32_t hacc_mm;
  bool bbr_lost;       /* в этом окне конфигурация в BBR оказалась потеряна (RESENT): старт холодный */
  bool speed_valid;    /* speed_mm_s достоверна (решение с gnssFixOK): без неё период и порог не меняются */
  uint32_t speed_mm_s; /* скорость над землёй, мм/с (NAV-PVT gSpeed) */
} purrgo_gnss_duty_input_t;

typedef enum
{
  PURRGO_GNSS_DUTY_STOPPED = 0,
  PURRGO_GNSS_DUTY_OFF,
  PURRGO_GNSS_DUTY_SEARCH,
  PURRGO_GNSS_DUTY_HOLD
} purrgo_gnss_duty_state_t;

/* События для лога: накапливаются в d->events, забираются purrgo_gnss_duty_take_events(). */
#define PURRGO_GNSS_DUTY_EV_ON     (1U << 0)   /* начато окно (холодное или горячее: d->long_timeout, d->cold_why) */
#define PURRGO_GNSS_DUTY_EV_COLD   (1U << 1)   /* окно стало холодным в процессе: d->cold_why */
#define PURRGO_GNSS_DUTY_EV_ACCEPT (1U << 2)   /* фикс принят, приёмник выключен */
#define PURRGO_GNSS_DUTY_EV_MISS   (1U << 3)   /* промах: окно кончилось без фикса, d->why */

typedef struct
{
  purrgo_gnss_duty_cfg_t cfg;
  purrgo_gnss_duty_ops_t ops;
  void *ctx;

  purrgo_gnss_duty_state_t state;
  uint32_t t_on;               /* момент включения (SEARCH, HOLD) */
  uint32_t t_fix;              /* момент первого годного решения (HOLD) */
  uint32_t t_next_start;       /* срок следующего включения (OFF) */
  uint32_t seq_seen;           /* fix_seq, с которым сравниваем */
  uint32_t last_pause_ms;      /* последняя назначенная пауза (для срока действия фикса) */
  uint32_t last_fix_ms;        /* момент последнего принятого фикса */
  uint32_t last_ttf_ms;        /* время от включения до первого годного решения последнего окна с фиксом (для лога) */
  uint32_t last_on_ms;         /* длительность последнего окна с принятым фиксом */
  uint32_t last_hacc_mm;       /* hAcc принятого фикса (0xFFFFFFFF - неизвестна) */
  uint32_t period_cur_ms;      /* действующий период между включениями (при адаптации зависит от скорости) */
  uint32_t accept_hacc_cur_mm; /* действующая достаточная точность, мм */
  uint32_t speed_mm_s;         /* сглаженная скорость, мм/с (have_speed) */
  uint32_t cycles;             /* число включений */
  uint32_t misses_total;       /* число промахов */
  uint32_t events;             /* PURRGO_GNSS_DUTY_EV_* */
  const char *why;             /* причина последнего выключения (статическая строка) */
  const char *cold_why;        /* почему текущее окно холодное (NULL - горячее) */
  uint16_t misses;             /* промахов подряд */
  bool have_fix;               /* когда-либо принимали фикс (или он был при входе) */
  bool long_timeout;           /* текущее включение - холодный старт */
  bool time_seen;              /* в этом включении уже была эпоха с известным временем */
  bool best_only;              /* в HOLD пока только решения без gnssFixOK (лучший доступный) */
  bool have_speed;             /* speed_mm_s известна (сбрасывается промахом: после перерыва скорость устарела) */
} purrgo_gnss_duty_t;

/* Параметры по умолчанию из PURRGO_GNSS_DUTY_* и PURRGO_GNSS_TRACKER_PERIOD_S (gnss_hw_config.h). */
void purrgo_gnss_duty_cfg_default(purrgo_gnss_duty_cfg_t *cfg);

void purrgo_gnss_duty_init(purrgo_gnss_duty_t *d, const purrgo_gnss_duty_cfg_t *cfg, const purrgo_gnss_duty_ops_t *ops,
                           void *ctx);

/*
 * Начало работы: сразу включает приёмник (power_on) и начинает поиск. recent_fix - в момент входа действующий фикс
 * был (старт горячий); при false первое окно холодное.
 */
void purrgo_gnss_duty_start(purrgo_gnss_duty_t *d, uint32_t now_ms, const purrgo_gnss_duty_input_t *in, bool recent_fix);

/* Конец работы: автомат останавливается, приёмник не трогается. */
void purrgo_gnss_duty_stop(purrgo_gnss_duty_t *d);

/* Раз в такт главного цикла. in - текущее решение приёмника. */
void purrgo_gnss_duty_tick(purrgo_gnss_duty_t *d, uint32_t now_ms, const purrgo_gnss_duty_input_t *in);

/* Через сколько мс автомату нужно действовать (0 - сейчас; UINT32_MAX - ничего не ждёт). Ограничивает сон МК. */
uint32_t purrgo_gnss_duty_wait_ms(const purrgo_gnss_duty_t *d, uint32_t now_ms);

/* Срок ожидания фикса в текущем окне, мс (горячий, холодный с учётом роста после промахов). */
uint32_t purrgo_gnss_duty_search_limit_ms(const purrgo_gnss_duty_t *d);

/* Срок, после которого молчание приёмника считается потерей фикса: пауза плюс ожидание фикса плюс запас. */
uint32_t purrgo_gnss_duty_fix_timeout_ms(const purrgo_gnss_duty_t *d);

/* Забрать накопленные события (PURRGO_GNSS_DUTY_EV_*) и сбросить. */
uint32_t purrgo_gnss_duty_take_events(purrgo_gnss_duty_t *d);

/*
 * Трекер платформы (один экземпляр, ops - purrgo_gnss_power_on/off с профилем TRACKER_EN). Без приёмника UBX
 * (PURRGO_GNSS_TRACKER_ACTIVE = 0) функции ничего не делают.
 */
void purrgo_gnss_tracker_start(uint32_t now_ms, const purrgo_gnss_duty_input_t *in, bool recent_fix);
/*
 * То же с выбором, считать ли окончанием окна "лучшее доступное" решение (gnssFixOK = 0, но тип 2D/3D и hAcc не хуже
 * PURRGO_GNSS_DUTY_BEST_HACC_M). Трекеру оно нужно (точка в треке лучше дыры), засыпанию навигации - нет: в помещении
 * приёмник выдаёт такие решения по трём слабым спутникам, и засып сразу заканчивался бы (шаг 9.1.18).
 */
void purrgo_gnss_tracker_start_ex(uint32_t now_ms, const purrgo_gnss_duty_input_t *in, bool recent_fix, bool accept_best);
/* Конфигурация в BBR приёмника потеряна (платформа узнаёт это при включении): текущее окно холодное. */
void purrgo_gnss_tracker_note_config_lost(void);
void purrgo_gnss_tracker_stop(void);                    /* выход: приёмник перезапускается с профилем навигации */
void purrgo_gnss_tracker_tick(uint32_t now_ms, const purrgo_gnss_duty_input_t *in);
uint32_t purrgo_gnss_tracker_wait_ms(uint32_t now_ms);
uint32_t purrgo_gnss_tracker_fix_timeout_ms(void);
bool purrgo_gnss_tracker_active(void);
bool purrgo_gnss_tracker_fix_accepted(void);           /* с purrgo_gnss_tracker_start() принят хотя бы один фикс */

#ifdef __cplusplus
}
#endif

#endif /* PURRGO_GNSS_DUTY_H */
