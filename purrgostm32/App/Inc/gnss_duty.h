/*
 * Шаг 7.8: политика окон GNSS (автомат без привязки к железу).
 *
 * Перенесён из старого проекта (src/core/gnss/gnss_duty.c) с правками по замерам нового (Plan.md, этап 7). Модуль
 * не знает ни HAL, ни лога, ни приёмника: решает, когда включить GNSS, когда принять фикс и выключить, как долго
 * ждать и как растить паузы при отсутствии сигнала. Действия выполняют функции ops (на плате: purrgo_gnss_power_on/off
 * и окно приёма в gnss_cycle.c), время и решение приёмника приходят параметрами, поэтому логика проверяется
 * host-тестом: tests/gnss_duty_test.c.
 *
 * Состояния:
 *   OFF     приёмник выключен, ждём срока следующего включения;
 *   SEARCH  включён, ждём фикс (таймаут: горячий PURRGO_GNSS_DUTY_FIX_TIMEOUT_S, холодный _COLD_TIMEOUT_S);
 *   HOLD    фикс получен, ждём точность не хуже PURRGO_GNSS_DUTY_ACCEPT_HACC_M, но не дольше _HOLD_MS;
 *   CONT    приёмник не выключается (PSMCT): включается, если несколько окон подряд занимали больше доли периода.
 *
 * Критерий фикса: новое решение (растёт fix_seq), gnssFixOK, тип не хуже _MIN_FIX_TYPE (3D), hAcc не хуже
 * _ACCEPT_HACC_M. Если фикс есть, а точность хуже, ждём лучшего до _HOLD_MS, потом принимается любой.
 *
 * Паузы. После принятого фикса период между началами включений PURRGO_GNSS_DUTY_PERIOD_S (пауза = период минус время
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
 *
 * Тяжёлое окно (шаг 7.8b) - принятое горячее окно, которое длилось (от включения до выключения, вместе с HOLD) дольше
 * _HEAVY_PCT процентов периода. Холодное окно (первое включение, старый фикс, BBR потерян) не считается ни тяжёлым, ни
 * лёгким: оно длинное по причине холодного старта, а не слабого неба, счёт тяжёлых не меняется. Лёгкое горячее окно и
 * промах обнуляют счёт. Если тяжёлых окон подряд _HEAVY_COUNT, приёмник дешевле не выключать: CONT (PSMCT). Порог
 * следует из токов: окно 27.5 мА против PSMCT около 13 мА после перехода в `opt`, безубыточность около 47 % периода
 * (замеры 7.7, 7.8a: хорошее небо 35 %, слабое около 71 %). Выход из CONT: _CONT_LOSS_S без фикса (как промах) или
 * _CONT_RETRY_S непрерывной работы (снова пробуем цикл, это не промах).
 */
#ifndef PURRGO_GNSS_DUTY_H
#define PURRGO_GNSS_DUTY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Параметры по умолчанию (секунды, если не сказано иное). Все можно задать флагом сборки -D. */
#ifndef PURRGO_GNSS_DUTY_PERIOD_S
#define PURRGO_GNSS_DUTY_PERIOD_S 15            /* период между началами включений после принятого фикса */
#endif
#ifndef PURRGO_GNSS_DUTY_FIX_TIMEOUT_S
#define PURRGO_GNSS_DUTY_FIX_TIMEOUT_S 25       /* ожидание фикса при горячем старте; при промахах не растёт */
#endif
#ifndef PURRGO_GNSS_DUTY_COLD_TIMEOUT_S
#define PURRGO_GNSS_DUTY_COLD_TIMEOUT_S 90      /* то же при холодном старте */
#endif
#ifndef PURRGO_GNSS_DUTY_COLD_STEP_S
#define PURRGO_GNSS_DUTY_COLD_STEP_S 60         /* рост холодного окна после каждого промаха подряд (0 - не растёт) */
#endif
#ifndef PURRGO_GNSS_DUTY_COLD_TIMEOUT_MAX_S
#define PURRGO_GNSS_DUTY_COLD_TIMEOUT_MAX_S 240 /* предел холодного окна: 90, 150, 210, 240, 240 ... */
#endif
#ifndef PURRGO_GNSS_DUTY_COLD_AGE_S
#define PURRGO_GNSS_DUTY_COLD_AGE_S 7200        /* фикс старше этого - следующий старт холодный (эфемериды живут 2-4 ч) */
#endif
#ifndef PURRGO_GNSS_DUTY_HOLD_MS
#define PURRGO_GNSS_DUTY_HOLD_MS 3000           /* сколько ждать точность после первого фикса (мс, 0 - принять сразу) */
#endif
#ifndef PURRGO_GNSS_DUTY_ACCEPT_HACC_M
#define PURRGO_GNSS_DUTY_ACCEPT_HACC_M 30       /* достаточная точность hAcc, м */
#endif
#ifndef PURRGO_GNSS_DUTY_MIN_FIX_TYPE
#define PURRGO_GNSS_DUTY_MIN_FIX_TYPE 3         /* 2 - 2D, 3 - 3D */
#endif
#ifndef PURRGO_GNSS_DUTY_MIN_PAUSE_S
#define PURRGO_GNSS_DUTY_MIN_PAUSE_S 1          /* наименьшая пауза с выключенным приёмником */
#endif
#ifndef PURRGO_GNSS_DUTY_MISS_PAUSE_S
#define PURRGO_GNSS_DUTY_MISS_PAUSE_S 30        /* пауза после первого промаха; дальше удваивается */
#endif
#ifndef PURRGO_GNSS_DUTY_BACKOFF_MAX_S
#define PURRGO_GNSS_DUTY_BACKOFF_MAX_S 600      /* предел паузы после промахов */
#endif
#ifndef PURRGO_GNSS_DUTY_HEAVY_PCT
#define PURRGO_GNSS_DUTY_HEAVY_PCT 50           /* окно длиннее этой доли периода (%) - тяжёлое */
#endif
#ifndef PURRGO_GNSS_DUTY_HEAVY_COUNT
#define PURRGO_GNSS_DUTY_HEAVY_COUNT 3          /* тяжёлых окон подряд до CONT (0 - CONT выключен) */
#endif
#ifndef PURRGO_GNSS_DUTY_CONT_RETRY_S
#define PURRGO_GNSS_DUTY_CONT_RETRY_S 600       /* через столько непрерывной работы снова пробуется цикл */
#endif
#ifndef PURRGO_GNSS_DUTY_CONT_LOSS_S
#define PURRGO_GNSS_DUTY_CONT_LOSS_S 60         /* столько без фикса - CONT кончается */
#endif

/* Параметры политики (мс). purrgo_gnss_duty_cfg_default() берёт их из макросов выше. */
typedef struct
{
  uint32_t period_ms;          /* период между началами включений */
  uint32_t fix_timeout_ms;     /* ожидание фикса при горячем старте */
  uint32_t cold_timeout_ms;    /* то же при холодном старте */
  uint32_t cold_step_ms;       /* на сколько растёт холодное окно после каждого промаха подряд (0 - не растёт) */
  uint32_t cold_max_ms;        /* предел холодного окна */
  uint32_t cold_age_ms;        /* возраст фикса, после которого старт считается холодным */
  uint32_t hold_ms;            /* ожидание хорошей точности после первого фикса (0 - принять сразу) */
  uint32_t accept_hacc_mm;     /* достаточная точность hAcc, мм */
  uint32_t min_pause_ms;       /* наименьшая пауза с выключенным приёмником */
  uint32_t miss_pause_ms;      /* пауза после первого промаха (0 - взять period_ms); дальше удваивается */
  uint32_t backoff_max_ms;     /* предел паузы после промахов */
  uint32_t cont_retry_ms;      /* через столько непрерывной работы снова пробовать цикл */
  uint32_t cont_loss_ms;       /* столько без фикса - непрерывный режим кончается */
  uint8_t  min_fix_type;       /* 2 - 2D, 3 - 3D */
  uint8_t  heavy_pct;          /* окно длиннее этой доли периода (%) - тяжёлое */
  uint8_t  heavy_count;        /* тяжёлых окон подряд до перехода в CONT; 0 - CONT выключен */
} purrgo_gnss_duty_cfg_t;

/* Действия над приёмником (ctx - пользовательский указатель). Могут блокировать. */
typedef struct
{
  void (*power_on)(void *ctx);           /* включить приёмник и начать окно приёма */
  void (*power_off)(void *ctx);          /* закончить окно приёма и выключить приёмник; причина - d->why */
  void (*enter_continuous)(void *ctx);   /* приёмник остаётся включённым: режим PSMCT (может быть NULL) */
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
} purrgo_gnss_duty_input_t;

typedef enum
{
  PURRGO_GNSS_DUTY_STOPPED = 0,
  PURRGO_GNSS_DUTY_OFF,
  PURRGO_GNSS_DUTY_SEARCH,
  PURRGO_GNSS_DUTY_HOLD,
  PURRGO_GNSS_DUTY_CONT
} purrgo_gnss_duty_state_t;

/* События для лога: накапливаются в d->events, забираются purrgo_gnss_duty_take_events(). */
#define PURRGO_GNSS_DUTY_EV_ON     (1U << 0)   /* начато окно (холодное или горячее: d->long_timeout, d->cold_why) */
#define PURRGO_GNSS_DUTY_EV_COLD   (1U << 1)   /* окно стало холодным в процессе: d->cold_why */
#define PURRGO_GNSS_DUTY_EV_ACCEPT (1U << 2)   /* фикс принят, приёмник выключен (или CONT: см. _EV_CONT) */
#define PURRGO_GNSS_DUTY_EV_MISS   (1U << 3)   /* промах: окно кончилось без фикса, d->why */
#define PURRGO_GNSS_DUTY_EV_CONT   (1U << 4)   /* переход в непрерывный режим */
#define PURRGO_GNSS_DUTY_EV_RETRY  (1U << 5)   /* конец непрерывного режима по сроку: пробуем цикл снова */

typedef struct
{
  purrgo_gnss_duty_cfg_t cfg;
  purrgo_gnss_duty_ops_t ops;
  void *ctx;

  purrgo_gnss_duty_state_t state;
  uint32_t t_on;               /* момент включения (SEARCH, HOLD) */
  uint32_t t_fix;              /* момент первого годного решения (HOLD) */
  uint32_t t_next_start;       /* срок следующего включения (OFF) */
  uint32_t t_cont_start;       /* начало CONT */
  uint32_t t_cont_fix;         /* последний фикс в CONT */
  uint32_t seq_seen;           /* fix_seq, с которым сравниваем */
  uint32_t last_pause_ms;      /* последняя назначенная пауза (для срока действия фикса) */
  uint32_t last_fix_ms;        /* момент последнего принятого фикса */
  uint32_t last_ttf_ms;        /* время от включения до первого годного решения последнего окна с фиксом (для лога) */
  uint32_t last_on_ms;         /* длительность последнего окна с принятым фиксом */
  uint32_t last_hacc_mm;       /* hAcc принятого фикса (0xFFFFFFFF - неизвестна) */
  uint32_t cycles;             /* число включений */
  uint32_t misses_total;       /* число промахов */
  uint32_t events;             /* PURRGO_GNSS_DUTY_EV_* */
  const char *why;             /* причина последнего выключения (статическая строка) */
  const char *cold_why;        /* почему текущее окно холодное (NULL - горячее) */
  uint16_t misses;             /* промахов подряд */
  uint8_t  heavy_run;          /* тяжёлых окон подряд */
  bool have_fix;               /* когда-либо принимали фикс (или он был при входе) */
  bool long_timeout;           /* текущее включение - холодный старт */
  bool time_seen;              /* в этом включении уже была эпоха с известным временем */
} purrgo_gnss_duty_t;

/* Параметры по умолчанию из макросов выше. */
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

/*
 * Срок, после которого молчание приёмника считается потерей фикса: пауза плюс ожидание фикса плюс запас (в CONT:
 * _CONT_LOSS_S плюс запас).
 */
uint32_t purrgo_gnss_duty_fix_timeout_ms(const purrgo_gnss_duty_t *d);

/* Забрать накопленные события (PURRGO_GNSS_DUTY_EV_*) и сбросить. */
uint32_t purrgo_gnss_duty_take_events(purrgo_gnss_duty_t *d);

#ifdef __cplusplus
}
#endif

#endif /* PURRGO_GNSS_DUTY_H */
