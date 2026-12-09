/*
 * Шаг 7.8: политика окон GNSS. См. gnss_duty.h. Модуль не использует HAL и лог: события для лога копятся в
 * d->events, действия вызываются через ops.
 */
#include "gnss_duty.h"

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
  cfg->period_ms       = (uint32_t)PURRGO_GNSS_DUTY_PERIOD_S * 1000U;
  cfg->fix_timeout_ms  = (uint32_t)PURRGO_GNSS_DUTY_FIX_TIMEOUT_S * 1000U;
  cfg->cold_timeout_ms = (uint32_t)PURRGO_GNSS_DUTY_COLD_TIMEOUT_S * 1000U;
  cfg->cold_step_ms    = (uint32_t)PURRGO_GNSS_DUTY_COLD_STEP_S * 1000U;
  cfg->cold_max_ms     = (uint32_t)PURRGO_GNSS_DUTY_COLD_TIMEOUT_MAX_S * 1000U;
  cfg->cold_age_ms     = (uint32_t)PURRGO_GNSS_DUTY_COLD_AGE_S * 1000U;
  cfg->hold_ms         = (uint32_t)PURRGO_GNSS_DUTY_HOLD_MS;
  cfg->accept_hacc_mm  = (uint32_t)PURRGO_GNSS_DUTY_ACCEPT_HACC_M * 1000U;
  cfg->min_pause_ms    = (uint32_t)PURRGO_GNSS_DUTY_MIN_PAUSE_S * 1000U;
  cfg->miss_pause_ms   = (uint32_t)PURRGO_GNSS_DUTY_MISS_PAUSE_S * 1000U;
  cfg->backoff_max_ms  = (uint32_t)PURRGO_GNSS_DUTY_BACKOFF_MAX_S * 1000U;
  cfg->cont_retry_ms   = (uint32_t)PURRGO_GNSS_DUTY_CONT_RETRY_S * 1000U;
  cfg->cont_loss_ms    = (uint32_t)PURRGO_GNSS_DUTY_CONT_LOSS_S * 1000U;
  cfg->min_fix_type    = (uint8_t)PURRGO_GNSS_DUTY_MIN_FIX_TYPE;
  cfg->heavy_pct       = (uint8_t)PURRGO_GNSS_DUTY_HEAVY_PCT;
  cfg->heavy_count     = (uint8_t)PURRGO_GNSS_DUTY_HEAVY_COUNT;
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
  d->heavy_run = 0U;
  d->events |= PURRGO_GNSS_DUTY_EV_MISS;
  go_off(d, now_ms, backoff_pause_ms(d));
}

static void enter_continuous(purrgo_gnss_duty_t *d, uint32_t now_ms)
{
  d->state = PURRGO_GNSS_DUTY_CONT;
  d->t_cont_start = now_ms;
  d->t_cont_fix = now_ms;
  d->heavy_run = 0U;
  d->events |= PURRGO_GNSS_DUTY_EV_CONT;
  if (d->ops.enter_continuous != NULL)
  {
    d->ops.enter_continuous(d->ctx);
  }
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
  d->events |= PURRGO_GNSS_DUTY_EV_ACCEPT;
  if (!d->long_timeout)
  {
    /* Горячее окно: тяжёлое, если оно заняло больше доли периода (счёт в 64 битах: период может быть часами). */
    const bool heavy = ((uint64_t)on_ms * 100U) > ((uint64_t)d->cfg.period_ms * d->cfg.heavy_pct);

    d->heavy_run = heavy ? ((d->heavy_run < UINT8_MAX) ? (uint8_t)(d->heavy_run + 1U) : d->heavy_run) : 0U;
  }
  /* Холодное окно длинное из-за холодного старта, а не слабого неба: счёт тяжёлых не меняется. */

  if ((d->cfg.heavy_count != 0U) && (d->heavy_run >= d->cfg.heavy_count))
  {
    enter_continuous(d, now_ms);
    return;
  }

  do_power_off(d, why);
  /* Период считается от начала включения: пауза = период минус время работы. */
  uint32_t pause = (d->cfg.period_ms > on_ms) ? (d->cfg.period_ms - on_ms) : 0U;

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
  d->heavy_run = 0U;
  d->have_fix = recent_fix;
  d->last_fix_ms = now_ms;
  d->last_pause_ms = d->cfg.period_ms;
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

static bool good_enough(const purrgo_gnss_duty_t *d, const purrgo_gnss_duty_input_t *in)
{
  return (d->cfg.hold_ms == 0U) || (in->acc_valid && (in->hacc_mm <= d->cfg.accept_hacc_mm));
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
    if (fix_ok(d, in))
    {
      d->t_fix = now_ms;
      if (good_enough(d, in))
      {
        accept(d, now_ms, in, "fix");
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
    if (fix_ok(d, in) && good_enough(d, in))
    {
      accept(d, now_ms, in, "fix");
      return;
    }
  }
  /* Фикс уже получен: по истечении ожидания принимается любой (даже если точность не улучшилась). */
  if (since(now_ms, d->t_fix) >= d->cfg.hold_ms)
  {
    accept(d, now_ms, in, "accuracy not reached");
  }
}

static void tick_cont(purrgo_gnss_duty_t *d, uint32_t now_ms, const purrgo_gnss_duty_input_t *in)
{
  if (in->fix_seq != d->seq_seen)
  {
    d->seq_seen = in->fix_seq;
    if (fix_ok(d, in))
    {
      d->t_cont_fix = now_ms;
      d->have_fix = true;
      d->last_fix_ms = now_ms;
      d->misses = 0U;
    }
  }
  if (since(now_ms, d->t_cont_fix) >= d->cfg.cont_loss_ms)
  {
    miss(d, now_ms, "lost in continuous mode");
    return;
  }
  if (since(now_ms, d->t_cont_start) >= d->cfg.cont_retry_ms)
  {
    do_power_off(d, "continuous retry");
    d->heavy_run = 0U;
    d->events |= PURRGO_GNSS_DUTY_EV_RETRY;
    go_off(d, now_ms, d->cfg.min_pause_ms);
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
  case PURRGO_GNSS_DUTY_CONT:
    tick_cont(d, now_ms, in);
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
  case PURRGO_GNSS_DUTY_CONT:
  {
    const uint32_t loss_spent = since(now_ms, d->t_cont_fix);
    const uint32_t retry_spent = since(now_ms, d->t_cont_start);
    const uint32_t loss = (d->cfg.cont_loss_ms > loss_spent) ? (d->cfg.cont_loss_ms - loss_spent) : 0U;
    const uint32_t retry = (d->cfg.cont_retry_ms > retry_spent) ? (d->cfg.cont_retry_ms - retry_spent) : 0U;

    return min_u32(loss, retry);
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
  if (d->state == PURRGO_GNSS_DUTY_CONT)
  {
    return d->cfg.cont_loss_ms + FIX_TIMEOUT_MARGIN_MS;
  }
  const uint32_t pause = (d->last_pause_ms != 0U) ? d->last_pause_ms : d->cfg.period_ms;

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
