/*
 * Шаг 7.8: политика окон GNSS. См. gnss_duty.h. Автомат не пишет в лог: события копятся в d->events
 * (их разбирает трекер платформы ниже), действия вызываются через ops.
 */
#include "purrgo/gnss_duty.h"
#include "purrgo/gnss_io.h"
#include "purrgo/logger.h"

#include <string.h>

#define HACC_UNKNOWN 0xFFFFFFFFU
/* Запас к сроку действия фикса, мс (purrgo_gnss_duty_fix_timeout_ms). */
#define FIX_TIMEOUT_MARGIN_MS 10000U

/* Разность моментов с учётом переполнения 32-битного счётчика: true, если now достиг t. */
static bool reached(uint32_t now, uint32_t t)
{
  return (int32_t)(now - t) >= 0;
}

/* Сколько мс прошло с t (0, если t в будущем: метка могла быть взята чуть позже now). */
static uint32_t since(uint32_t now, uint32_t t)
{
  const int32_t diff = (int32_t)(now - t);

  return (diff > 0) ? (uint32_t)diff : 0U;
}

/* Сколько мс осталось до t (0, если срок наступил). */
static uint32_t until(uint32_t now, uint32_t t)
{
  const int32_t diff = (int32_t)(t - now);

  return (diff > 0) ? (uint32_t)diff : 0U;
}

static uint32_t min_u32(uint32_t a, uint32_t b)
{
  return (a < b) ? a : b;
}

static uint32_t max_u32(uint32_t a, uint32_t b)
{
  return (a > b) ? a : b;
}

void purrgo_gnss_duty_cfg_default(purrgo_gnss_duty_cfg_t *cfg)
{
  if (cfg == NULL)
  {
    return;
  }
  cfg->period_ms       = (uint32_t)PURRGO_GNSS_TRACKER_PERIOD_S * 1000U;
  cfg->fix_timeout_ms  = (uint32_t)PURRGO_GNSS_DUTY_FIX_TIMEOUT_S * 1000U;
  cfg->cold_timeout_ms = (uint32_t)PURRGO_GNSS_DUTY_COLD_TIMEOUT_S * 1000U;
  cfg->cold_step_ms    = (uint32_t)PURRGO_GNSS_DUTY_COLD_STEP_S * 1000U;
  cfg->cold_max_ms     = (uint32_t)PURRGO_GNSS_DUTY_COLD_TIMEOUT_MAX_S * 1000U;
  cfg->cold_age_ms     = (uint32_t)PURRGO_GNSS_DUTY_COLD_AGE_S * 1000U;
  cfg->hold_ms         = (uint32_t)PURRGO_GNSS_DUTY_HOLD_MS;
  cfg->accept_hacc_mm  = (uint32_t)PURRGO_GNSS_DUTY_ACCEPT_HACC_M * 1000U;
  cfg->spacing_mm      = (uint32_t)PURRGO_GNSS_TRACK_SPACING_M * 1000U;
  cfg->period_min_ms   = (uint32_t)PURRGO_GNSS_TRACK_PERIOD_MIN_S * 1000U;
  cfg->period_max_ms   = (uint32_t)PURRGO_GNSS_TRACK_PERIOD_MAX_S * 1000U;
  cfg->still_mm_s      = (uint32_t)PURRGO_GNSS_TRACK_STILL_MM_S;
  cfg->accept_hacc_max_mm = (uint32_t)PURRGO_GNSS_DUTY_ACCEPT_HACC_MAX_M * 1000U;
  cfg->accept_hacc_pct = (uint8_t)PURRGO_GNSS_DUTY_ACCEPT_HACC_PCT;
  cfg->best_hacc_mm    = (uint32_t)PURRGO_GNSS_DUTY_BEST_HACC_M * 1000U;
  cfg->min_pause_ms    = (uint32_t)PURRGO_GNSS_DUTY_MIN_PAUSE_S * 1000U;
  cfg->miss_pause_ms   = (uint32_t)PURRGO_GNSS_DUTY_MISS_PAUSE_S * 1000U;
  cfg->backoff_max_ms  = (uint32_t)PURRGO_GNSS_DUTY_BACKOFF_MAX_S * 1000U;
  cfg->min_fix_type    = (uint8_t)PURRGO_GNSS_DUTY_MIN_FIX_TYPE;
}

void purrgo_gnss_duty_init(purrgo_gnss_duty_t *d, const purrgo_gnss_duty_cfg_t *cfg, const purrgo_gnss_duty_ops_t *ops,
                           void *ctx)
{
  if (d == NULL)
  {
    return;
  }
  memset(d, 0, sizeof *d);
  if (cfg != NULL)
  {
    d->cfg = *cfg;
  }
  else
  {
    purrgo_gnss_duty_cfg_default(&d->cfg);
  }
  if (ops != NULL)
  {
    d->ops = *ops;
  }
  d->ctx = ctx;
  d->state = PURRGO_GNSS_DUTY_STOPPED;
  d->last_hacc_mm = HACC_UNKNOWN;
  d->period_cur_ms = d->cfg.period_ms;
  d->accept_hacc_cur_mm = d->cfg.accept_hacc_mm;
}

static void do_power_on(purrgo_gnss_duty_t *d)
{
  if (d->ops.power_on != NULL)
  {
    d->ops.power_on(d->ctx);
  }
}

static void do_power_off(purrgo_gnss_duty_t *d, const char *why)
{
  d->why = why;
  if (d->ops.power_off != NULL)
  {
    d->ops.power_off(d->ctx);
  }
}

/* Холодный старт по возрасту: фикса ещё не было или он слишком стар, эфемериды устарели. */
static const char *cold_reason_at_start(const purrgo_gnss_duty_t *d, uint32_t now_ms)
{
  if (!d->have_fix)
  {
    return "no fix yet";
  }
  if (since(now_ms, d->last_fix_ms) > d->cfg.cold_age_ms)
  {
    return "last fix is old";
  }
  return NULL;
}

/* Окно стало холодным в процессе (время неизвестно, BBR потерян): срок ожидания вырастает до холодного. */
static void mark_cold(purrgo_gnss_duty_t *d, const char *why)
{
  if (!d->long_timeout)
  {
    d->long_timeout = true;
    d->cold_why = why;
    d->events |= PURRGO_GNSS_DUTY_EV_COLD;
  }
}

/*
 * Срок ожидания фикса в текущем включении. Горячий старт: fix_timeout_ms, он при промахах не растёт. Холодный
 * старт: после каждого промаха подряд окно удлиняется на cold_step_ms, но не выше cold_max_ms.
 */
uint32_t purrgo_gnss_duty_search_limit_ms(const purrgo_gnss_duty_t *d)
{
  uint32_t limit;

  if (d == NULL)
  {
    return 0U;
  }
  limit = d->cfg.cold_timeout_ms;
  if (!d->long_timeout)
  {
    return d->cfg.fix_timeout_ms;
  }
  if (d->cfg.cold_step_ms != 0U)
  {
    const uint32_t cap = max_u32(d->cfg.cold_max_ms, limit);

    for (uint16_t i = 0U; (i < d->misses) && (limit < cap); i++)
    {
      limit = (limit > (UINT32_MAX - d->cfg.cold_step_ms)) ? cap : (limit + d->cfg.cold_step_ms);
    }
    if (limit > cap)
    {
      limit = cap;
    }
  }
  return limit;
}

static void start_search(purrgo_gnss_duty_t *d, uint32_t now_ms, const purrgo_gnss_duty_input_t *in)
{
  d->state = PURRGO_GNSS_DUTY_SEARCH;
  d->cycles++;
  d->t_on = now_ms;
  d->seq_seen = in->fix_seq;
  d->cold_why = cold_reason_at_start(d, now_ms);
  d->long_timeout = (d->cold_why != NULL);
  d->time_seen = false;
  d->best_only = false;
  d->events |= PURRGO_GNSS_DUTY_EV_ON;
  do_power_on(d);   /* может блокировать: момент включения уже взят */
}

/* Пауза после промаха: miss_pause_ms, затем удвоение с каждым следующим промахом до предела. */
static uint32_t backoff_pause_ms(const purrgo_gnss_duty_t *d)
{
  const uint32_t base = (d->cfg.miss_pause_ms != 0U) ? d->cfg.miss_pause_ms : d->cfg.period_ms;
  const uint32_t limit = max_u32(d->cfg.backoff_max_ms, base);
  uint32_t pause = base;

  for (uint16_t i = 1U; (i < d->misses) && (pause < limit); i++)
  {
    pause = (pause > (UINT32_MAX / 2U)) ? limit : (pause * 2U);
  }
  return max_u32(min_u32(pause, limit), d->cfg.min_pause_ms);
}

static void go_off(purrgo_gnss_duty_t *d, uint32_t now_ms, uint32_t pause_ms)
{
  d->state = PURRGO_GNSS_DUTY_OFF;
  d->last_pause_ms = pause_ms;
  d->t_next_start = now_ms + pause_ms;
}

static void miss(purrgo_gnss_duty_t *d, uint32_t now_ms, const char *why)
{
  do_power_off(d, why);
  d->misses = (d->misses < UINT16_MAX) ? (uint16_t)(d->misses + 1U) : d->misses;
  d->misses_total++;
  d->have_speed = false;   /* после перерыва скорость устарела: сглаживание начнётся заново */
  d->events |= PURRGO_GNSS_DUTY_EV_MISS;
  go_off(d, now_ms, backoff_pause_ms(d));
}

/*
 * Период и достаточная точность по скорости принятого фикса. Скорость сглаживается вдвое с прежней (допплеровская
 * скорость точна и при плохой позиции, но на стоянке шумит). Решение без достоверной скорости (best available,
 * gnssFixOK = 0) оставляет период и порог как были.
 */
static void adapt_to_speed(purrgo_gnss_duty_t *d, const purrgo_gnss_duty_input_t *in)
{
  if ((d->cfg.spacing_mm == 0U) || !in->speed_valid)
  {
    return;
  }
  d->speed_mm_s = d->have_speed ? (uint32_t)(((uint64_t)d->speed_mm_s + in->speed_mm_s) / 2U) : in->speed_mm_s;
  d->have_speed = true;

  const uint32_t pmax = max_u32(d->cfg.period_max_ms, d->cfg.period_min_ms);
  uint32_t period;

  if (d->speed_mm_s < d->cfg.still_mm_s)
  {
    period = pmax;   /* стоим: точки на одном месте, редкие окна */
  }
  else
  {
    /* мм / (мм/с) = с: период, мс = расстояние * 1000 / скорость. */
    const uint64_t ms = ((uint64_t)d->cfg.spacing_mm * 1000U) / d->speed_mm_s;

    period = (ms > pmax) ? pmax : (uint32_t)ms;
    period = max_u32(period, d->cfg.period_min_ms);
  }
  d->period_cur_ms = period;

  /* Расстояние между точками при этом периоде, мм, и доля его, считающаяся достаточной точностью. */
  const uint64_t spacing = ((uint64_t)d->speed_mm_s * period) / 1000U;
  const uint64_t need = (spacing * d->cfg.accept_hacc_pct) / 100U;
  const uint32_t hmax = max_u32(d->cfg.accept_hacc_max_mm, d->cfg.accept_hacc_mm);

  d->accept_hacc_cur_mm = (need > hmax) ? hmax : max_u32((uint32_t)need, d->cfg.accept_hacc_mm);
}

static void accept(purrgo_gnss_duty_t *d, uint32_t now_ms, const purrgo_gnss_duty_input_t *in, const char *why)
{
  const uint32_t on_ms = since(now_ms, d->t_on);
  const uint32_t ttf_ms = since(d->t_fix, d->t_on);   /* только для лога: время до первого годного решения */

  d->last_on_ms = on_ms;
  d->last_ttf_ms = ttf_ms;
  d->last_hacc_mm = in->acc_valid ? in->hacc_mm : HACC_UNKNOWN;
  d->misses = 0U;
  d->have_fix = true;
  d->last_fix_ms = now_ms;
  d->why = why;
  adapt_to_speed(d, in);
  d->events |= PURRGO_GNSS_DUTY_EV_ACCEPT;
  do_power_off(d, why);
  /* Период считается от начала включения: пауза = период минус время работы. */
  uint32_t pause = (d->period_cur_ms > on_ms) ? (d->period_cur_ms - on_ms) : 0U;

  pause = max_u32(pause, d->cfg.min_pause_ms);
  go_off(d, now_ms, pause);
}

void purrgo_gnss_duty_start(purrgo_gnss_duty_t *d, uint32_t now_ms, const purrgo_gnss_duty_input_t *in, bool recent_fix)
{
  purrgo_gnss_duty_input_t none;

  if (d == NULL)
  {
    return;
  }
  if (in == NULL)
  {
    memset(&none, 0, sizeof none);
    in = &none;
  }
  d->misses = 0U;
  d->have_fix = recent_fix;
  d->last_fix_ms = now_ms;
  d->last_pause_ms = d->period_cur_ms;
  start_search(d, now_ms, in);
}

void purrgo_gnss_duty_stop(purrgo_gnss_duty_t *d)
{
  if (d != NULL)
  {
    d->state = PURRGO_GNSS_DUTY_STOPPED;
  }
}

/*
 * Решение годится: valid (gnssFixOK) и тип не хуже минимального. Тип 0 - "не передан": доверяем признаку valid.
 * Тип 1 - приёмник сам говорит "нет фикса".
 */
static bool fix_ok(const purrgo_gnss_duty_t *d, const purrgo_gnss_duty_input_t *in)
{
  return in->valid && ((in->fix_type == 0U) || (in->fix_type >= d->cfg.min_fix_type));
}

/*
 * Лучший доступный фикс: gnssFixOK = 0, но приёмник считает позицию (тип не хуже минимального, 2D или 3D) и hAcc известна
 * и не хуже best_hacc_mm. Тип 0 ("не передан") и 1 ("нет фикса") сюда не попадают.
 */
static bool fix_best(const purrgo_gnss_duty_t *d, const purrgo_gnss_duty_input_t *in)
{
  return !in->valid && (d->cfg.best_hacc_mm != 0U) && (in->fix_type >= 2U) && (in->fix_type >= d->cfg.min_fix_type) &&
         in->acc_valid && (in->hacc_mm <= d->cfg.best_hacc_mm);
}

static bool good_enough(const purrgo_gnss_duty_t *d, const purrgo_gnss_duty_input_t *in)
{
  return (d->cfg.hold_ms == 0U) || (in->acc_valid && (in->hacc_mm <= d->accept_hacc_cur_mm));
}

static void tick_search(purrgo_gnss_duty_t *d, uint32_t now_ms, const purrgo_gnss_duty_input_t *in)
{
  if (in->bbr_lost)
  {
    /* Конфигурация в BBR пропала, а с ней часы и эфемериды: старт холодный (признак приходит вне эпох). */
    mark_cold(d, "BBR lost");
  }

  if (in->fix_seq != d->seq_seen)
  {
    d->seq_seen = in->fix_seq;
    if (in->time_valid)
    {
      d->time_seen = true;
    }
    else if (!d->time_seen)
    {
      mark_cold(d, "receiver does not know the time");
    }
    const bool ok = fix_ok(d, in);

    if (ok || fix_best(d, in))
    {
      d->t_fix = now_ms;
      d->best_only = !ok;
      if (good_enough(d, in))
      {
        accept(d, now_ms, in, ok ? "fix" : "best available");
        return;
      }
      d->state = PURRGO_GNSS_DUTY_HOLD;
      return;
    }
  }

  if (since(now_ms, d->t_on) >= purrgo_gnss_duty_search_limit_ms(d))
  {
    miss(d, now_ms, d->long_timeout ? "cold timeout" : "timeout");
  }
}

static void tick_hold(purrgo_gnss_duty_t *d, uint32_t now_ms, const purrgo_gnss_duty_input_t *in)
{
  if (in->fix_seq != d->seq_seen)
  {
    d->seq_seen = in->fix_seq;
    const bool ok = fix_ok(d, in);

    if (ok)
    {
      d->best_only = false;
    }
    if ((ok || fix_best(d, in)) && good_enough(d, in))
    {
      accept(d, now_ms, in, d->best_only ? "best available" : "fix");
      return;
    }
  }
  /* Фикс уже получен: по истечении ожидания принимается любой (даже если точность не улучшилась). */
  if (since(now_ms, d->t_fix) >= d->cfg.hold_ms)
  {
    accept(d, now_ms, in, d->best_only ? "best available" : "accuracy not reached");
  }
}

void purrgo_gnss_duty_tick(purrgo_gnss_duty_t *d, uint32_t now_ms, const purrgo_gnss_duty_input_t *in)
{
  purrgo_gnss_duty_input_t none;

  if (d == NULL)
  {
    return;
  }
  if (in == NULL)
  {
    memset(&none, 0, sizeof none);
    in = &none;
  }

  switch (d->state)
  {
  case PURRGO_GNSS_DUTY_OFF:
    if (reached(now_ms, d->t_next_start))
    {
      start_search(d, now_ms, in);
    }
    break;
  case PURRGO_GNSS_DUTY_SEARCH:
    tick_search(d, now_ms, in);
    break;
  case PURRGO_GNSS_DUTY_HOLD:
    tick_hold(d, now_ms, in);
    break;
  case PURRGO_GNSS_DUTY_STOPPED:
  default:
    break;
  }
}

uint32_t purrgo_gnss_duty_wait_ms(const purrgo_gnss_duty_t *d, uint32_t now_ms)
{
  if (d == NULL)
  {
    return UINT32_MAX;
  }
  switch (d->state)
  {
  case PURRGO_GNSS_DUTY_OFF:
    return until(now_ms, d->t_next_start);
  case PURRGO_GNSS_DUTY_SEARCH:
  {
    const uint32_t limit = purrgo_gnss_duty_search_limit_ms(d);
    const uint32_t spent = since(now_ms, d->t_on);

    return (limit > spent) ? (limit - spent) : 0U;
  }
  case PURRGO_GNSS_DUTY_HOLD:
  {
    const uint32_t spent = since(now_ms, d->t_fix);

    return (d->cfg.hold_ms > spent) ? (d->cfg.hold_ms - spent) : 0U;
  }
  case PURRGO_GNSS_DUTY_STOPPED:
  default:
    return UINT32_MAX;
  }
}

uint32_t purrgo_gnss_duty_fix_timeout_ms(const purrgo_gnss_duty_t *d)
{
  if (d == NULL)
  {
    return FIX_TIMEOUT_MARGIN_MS;
  }
  const uint32_t pause = (d->last_pause_ms != 0U) ? d->last_pause_ms : d->period_cur_ms;

  return pause + purrgo_gnss_duty_search_limit_ms(d) + FIX_TIMEOUT_MARGIN_MS;
}

uint32_t purrgo_gnss_duty_take_events(purrgo_gnss_duty_t *d)
{
  uint32_t ev;

  if (d == NULL)
  {
    return 0U;
  }
  ev = d->events;
  d->events = 0U;
  return ev;
}

/* ------------------------------------------------------------------------------------------------------------- */
/* Трекер платформы                                                                                              */
/* ------------------------------------------------------------------------------------------------------------- */

#if PURRGO_GNSS_TRACKER_ACTIVE

static purrgo_gnss_duty_t s_tracker;
static bool s_tracker_active;
static bool s_config_lost;   /* до следующего такта автомата */
/* Окно с принятым фиксом было (s_tracker.have_fix не годится: он true уже при горячем входе). */
static bool s_fix_accepted;

static void tracker_log_events(void)
{
    const uint32_t ev = purrgo_gnss_duty_take_events(&s_tracker);

    if ((ev & PURRGO_GNSS_DUTY_EV_ON) != 0U) {
        PURRGO_LOGI("GNSS duty: window #%lu, %s%s\r\n", (unsigned long)s_tracker.cycles,
                    s_tracker.long_timeout ? "cold: " : "hot",
                    (s_tracker.cold_why != NULL) ? s_tracker.cold_why : "");
    }
    if ((ev & PURRGO_GNSS_DUTY_EV_COLD) != 0U) {
        PURRGO_LOGI("GNSS duty: window became cold: %s\r\n", s_tracker.cold_why);
    }
    if ((ev & PURRGO_GNSS_DUTY_EV_ACCEPT) != 0U) {
        PURRGO_LOGI("GNSS duty: fix in %lu ms, on %lu ms, hAcc %lu mm (%s), pause %lu ms, speed %lu mm/s, period %lu ms, next hAcc <= %lu mm\r\n",
                    (unsigned long)s_tracker.last_ttf_ms, (unsigned long)s_tracker.last_on_ms,
                    (unsigned long)s_tracker.last_hacc_mm, s_tracker.why, (unsigned long)s_tracker.last_pause_ms,
                    (unsigned long)s_tracker.speed_mm_s, (unsigned long)s_tracker.period_cur_ms,
                    (unsigned long)s_tracker.accept_hacc_cur_mm);
    }
    if ((ev & PURRGO_GNSS_DUTY_EV_MISS) != 0U) {
        PURRGO_LOGI("GNSS duty: no fix (%s), misses %u, pause %lu ms\r\n", s_tracker.why,
                    (unsigned)s_tracker.misses, (unsigned long)s_tracker.last_pause_ms);
    }
}

static void tracker_power_on(void *ctx)
{
    (void)ctx;
    purrgo_gnss_restart_profile(PURRGO_GNSS_PROFILE_TRACKER_EN);
}

static void tracker_power_off(void *ctx)
{
    (void)ctx;
    purrgo_gnss_power_off();
}

void purrgo_gnss_tracker_start_ex(uint32_t now_ms, const purrgo_gnss_duty_input_t *in, bool recent_fix, bool accept_best)
{
    static const purrgo_gnss_duty_ops_t ops = { tracker_power_on, tracker_power_off };
    purrgo_gnss_duty_cfg_t cfg;

    purrgo_gnss_duty_cfg_default(&cfg);
    if (!accept_best)
    {
        cfg.best_hacc_mm = 0U;   /* только настоящий фикс (gnssFixOK) заканчивает окно */
    }
    purrgo_gnss_duty_init(&s_tracker, &cfg, &ops, NULL);
    s_tracker_active = true;
    s_config_lost = false;
    s_fix_accepted = false;
    purrgo_gnss_duty_start(&s_tracker, now_ms, in, recent_fix);
    tracker_log_events();
}

void purrgo_gnss_tracker_start(uint32_t now_ms, const purrgo_gnss_duty_input_t *in, bool recent_fix)
{
    purrgo_gnss_tracker_start_ex(now_ms, in, recent_fix, true);
}

void purrgo_gnss_tracker_note_config_lost(void)
{
    s_config_lost = s_tracker_active;
}

void purrgo_gnss_tracker_stop(void)
{
    if (!s_tracker_active) {
        return;
    }
    s_tracker_active = false;
    purrgo_gnss_duty_stop(&s_tracker);
    /* Навигации нужны PSMCT и полный набор сообщений: приёмник включается заново с профилем навигации. */
    purrgo_gnss_restart_profile(PURRGO_GNSS_PROFILE_NAV);
}

void purrgo_gnss_tracker_tick(uint32_t now_ms, const purrgo_gnss_duty_input_t *in)
{
    purrgo_gnss_duty_input_t input = { 0 };

    if (!s_tracker_active) {
        return;
    }
    if (in != NULL) {
        input = *in;
    }
    input.bbr_lost = input.bbr_lost || s_config_lost;
    s_config_lost = false;
    purrgo_gnss_duty_tick(&s_tracker, now_ms, &input);
    if ((s_tracker.events & PURRGO_GNSS_DUTY_EV_ACCEPT) != 0U) {
        s_fix_accepted = true;
    }
    tracker_log_events();
}

uint32_t purrgo_gnss_tracker_wait_ms(uint32_t now_ms)
{
    return s_tracker_active ? purrgo_gnss_duty_wait_ms(&s_tracker, now_ms) : UINT32_MAX;
}

uint32_t purrgo_gnss_tracker_fix_timeout_ms(void)
{
    return purrgo_gnss_duty_fix_timeout_ms(&s_tracker);
}

bool purrgo_gnss_tracker_active(void)
{
    return s_tracker_active;
}

bool purrgo_gnss_tracker_fix_accepted(void)
{
    return s_tracker_active && s_fix_accepted;
}

#else /* !PURRGO_GNSS_TRACKER_ACTIVE */

void purrgo_gnss_tracker_start(uint32_t now_ms, const purrgo_gnss_duty_input_t *in, bool recent_fix)
{
    (void)now_ms;
    (void)in;
    (void)recent_fix;
}

void purrgo_gnss_tracker_start_ex(uint32_t now_ms, const purrgo_gnss_duty_input_t *in, bool recent_fix, bool accept_best)
{
    (void)now_ms;
    (void)in;
    (void)recent_fix;
    (void)accept_best;
}

void purrgo_gnss_tracker_note_config_lost(void)
{
}

void purrgo_gnss_tracker_stop(void)
{
}

void purrgo_gnss_tracker_tick(uint32_t now_ms, const purrgo_gnss_duty_input_t *in)
{
    (void)now_ms;
    (void)in;
}

uint32_t purrgo_gnss_tracker_wait_ms(uint32_t now_ms)
{
    (void)now_ms;
    return UINT32_MAX;
}

uint32_t purrgo_gnss_tracker_fix_timeout_ms(void)
{
    return 5000U;   /* вне цикла по EN срок задаёт app_fsm.c (PURRGO_GNSS_FIX_TIMEOUT_MS и т. д.) */
}

bool purrgo_gnss_tracker_active(void)
{
    return false;
}

bool purrgo_gnss_tracker_fix_accepted(void)
{
    return false;
}

#endif /* PURRGO_GNSS_TRACKER_ACTIVE */
