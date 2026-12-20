/*
 * Профилировка загрузки ядра. См. loadmon.h.
 */
#include "loadmon.h"

#if PURRGO_LOAD_PROFILE

#include <stdbool.h>
#include <stdio.h>

#include "log.h"
#include "main.h"

#define CAT_OTHER   (PURRGO_LOAD_CAT_COUNT)
#define CAT_N       (PURRGO_LOAD_CAT_COUNT + 1U)
#define STACK_DEPTH 6U

static uint32_t s_win_start;       /* начало окна, мс */
static bool     s_win_open;
static uint32_t s_ms[CAT_N];       /* run по категориям */
static uint32_t s_sleep_ms;
static uint32_t s_stop_ms;
static uint32_t s_fast_ms;
static uint32_t s_sleep_n;
static uint32_t s_stop_n;
static uint32_t s_fast_n;
static int      s_state_first = -1;

static uint8_t  s_cur = CAT_OTHER;   /* текущая категория */
static uint8_t  s_stack[STACK_DEPTH];
static uint8_t  s_depth;
static uint32_t s_last;              /* когда последний раз списывали время */

static uint32_t s_enter_ms;
static purrgo_load_kind_t s_kind;
static bool s_inside;

/* Списать время с прошлой отметки на текущую категорию. */
static void charge(uint32_t now)
{
  if (s_win_open)   /* до первого purrgo_load_service() окна нет: загрузка в первый отчёт не входит */
  {
    s_ms[s_cur] += now - s_last;
  }
  s_last = now;
}

void purrgo_load_begin(purrgo_load_cat_t cat)
{
  charge(HAL_GetTick());
  if (s_depth < STACK_DEPTH)
  {
    s_stack[s_depth] = s_cur;
  }
  s_depth++;   /* глубже STACK_DEPTH - счётчик растёт, категория не меняется: end() вернёт баланс */
  if (s_depth <= STACK_DEPTH)
  {
    s_cur = (uint8_t)cat;
  }
}

void purrgo_load_end(void)
{
  if (s_depth == 0U)
  {
    return;
  }
  charge(HAL_GetTick());
  s_depth--;
  if (s_depth < STACK_DEPTH)
  {
    s_cur = s_stack[s_depth];
  }
}

void purrgo_load_enter(purrgo_load_kind_t kind)
{
  const uint32_t now = HAL_GetTick();

  charge(now);   /* всё до сна - run */
  s_kind = kind;
  s_enter_ms = now;
  s_inside = true;
}

void purrgo_load_leave(void)
{
  if (!s_inside)
  {
    return;
  }
  s_inside = false;

  const uint32_t now = HAL_GetTick();
  const uint32_t ms = now - s_enter_ms;

  s_last = now;   /* сон в категории не списывается */
  if (!s_win_open)
  {
    return;
  }
  if (s_kind == PURRGO_LOAD_STOP2)
  {
    s_stop_ms += ms;
    s_stop_n++;
  }
  else
  {
    s_sleep_ms += ms;
    s_sleep_n++;
  }
}

void purrgo_load_fast(uint32_t ms)
{
  if (!s_win_open)
  {
    return;
  }
  s_fast_ms += ms;
  s_fast_n++;
}

/* Доля в десятых долях процента, 0..1000. */
static uint32_t permille(uint32_t part, uint32_t whole)
{
  return (whole == 0U) ? 0U : (uint32_t)(((uint64_t)part * 1000U) / whole);
}

#define PCT(p) (unsigned long)((p) / 10U), (unsigned long)((p) % 10U)

void purrgo_load_service(uint32_t now, int state)
{
  if (!s_win_open)
  {
    s_win_open = true;
    s_win_start = now;
    s_last = now;
    s_state_first = state;
    return;
  }

  const uint32_t win = now - s_win_start;

  if (win < ((uint32_t)(PURRGO_LOAD_REPORT_S) * 1000U))
  {
    return;
  }

  charge(HAL_GetTick());

  uint32_t run = 0U;

  for (uint32_t i = 0U; i < CAT_N; i++)
  {
    run += s_ms[i];
  }

  char st[12];

  if (state == s_state_first)
  {
    (void)snprintf(st, sizeof st, "%d", state);
  }
  else
  {
    (void)snprintf(st, sizeof st, "%d>%d", s_state_first, state);
  }

  purrgo_log("Load: state %s %lu.%lu s: run %lu.%lu%%, sleep %lu.%lu%%, stop2 %lu.%lu%%; wakes: stop2 %lu, sleep %lu, "
             "frames %lu (80 MHz %lu.%lu%%)",
             st, (unsigned long)(win / 1000U), (unsigned long)((win % 1000U) / 100U), PCT(permille(run, win)),
             PCT(permille(s_sleep_ms, win)), PCT(permille(s_stop_ms, win)), (unsigned long)s_stop_n,
             (unsigned long)s_sleep_n, (unsigned long)s_fast_n, PCT(permille(s_fast_ms, win)));
  purrgo_log("Run: app %lu.%lu%%, gnss %lu.%lu%%, render %lu.%lu%%, disp %lu.%lu%%, sd %lu.%lu%%, log %lu.%lu%%, "
             "other %lu.%lu%%",
             PCT(permille(s_ms[PURRGO_LOAD_APP], win)), PCT(permille(s_ms[PURRGO_LOAD_GNSS], win)),
             PCT(permille(s_ms[PURRGO_LOAD_RENDER], win)), PCT(permille(s_ms[PURRGO_LOAD_DISPLAY], win)),
             PCT(permille(s_ms[PURRGO_LOAD_SD], win)), PCT(permille(s_ms[PURRGO_LOAD_LOG], win)),
             PCT(permille(s_ms[CAT_OTHER], win)));
  purrgo_log("Run2: pack %lu.%lu%%, spi %lu.%lu%%, presleep %lu.%lu%%, postwake %lu.%lu%%",
             PCT(permille(s_ms[PURRGO_LOAD_PACK], win)), PCT(permille(s_ms[PURRGO_LOAD_SPI], win)),
             PCT(permille(s_ms[PURRGO_LOAD_PRESLEEP], win)), PCT(permille(s_ms[PURRGO_LOAD_POSTWAKE], win)));

  /* Печать идёт в категорию log: её время попадёт в следующее окно, как и положено. */
  const uint32_t t = HAL_GetTick();

  s_win_start = t;
  s_last = t;
  s_state_first = state;
  for (uint32_t i = 0U; i < CAT_N; i++)
  {
    s_ms[i] = 0U;
  }
  s_sleep_ms = 0U;
  s_stop_ms = 0U;
  s_fast_ms = 0U;
  s_sleep_n = 0U;
  s_stop_n = 0U;
  s_fast_n = 0U;
}

#endif /* PURRGO_LOAD_PROFILE */
