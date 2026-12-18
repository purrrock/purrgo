/*
 * Профилировка загрузки ядра. См. loadmon.h.
 */
#include "loadmon.h"

#if PURRGO_LOAD_PROFILE

#include <stdbool.h>

#include "log.h"
#include "main.h"

static uint32_t s_win_start;       /* начало окна, мс */
static bool     s_win_open;
static uint32_t s_sleep_ms;
static uint32_t s_stop_ms;
static uint32_t s_fast_ms;
static uint32_t s_sleep_n;
static uint32_t s_stop_n;
static uint32_t s_fast_n;
static uint32_t s_log_ms;          /* печать предыдущего отчёта, мс */

static uint32_t s_enter_ms;
static purrgo_load_kind_t s_kind;
static bool s_inside;

void purrgo_load_enter(purrgo_load_kind_t kind)
{
  s_kind = kind;
  s_enter_ms = HAL_GetTick();
  s_inside = true;
}

void purrgo_load_leave(void)
{
  if (!s_inside)
  {
    return;
  }
  s_inside = false;

  const uint32_t ms = HAL_GetTick() - s_enter_ms;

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
  s_fast_ms += ms;
  s_fast_n++;
}

/* Доля в десятых долях процента, 0..1000. */
static uint32_t permille(uint32_t part, uint32_t whole)
{
  return (whole == 0U) ? 0U : (uint32_t)(((uint64_t)part * 1000U) / whole);
}

void purrgo_load_service(uint32_t now)
{
  if (!s_win_open)
  {
    s_win_open = true;
    s_win_start = now;
    return;
  }

  const uint32_t win = now - s_win_start;

  if (win < ((uint32_t)(PURRGO_LOAD_REPORT_S) * 1000U))
  {
    return;
  }

  uint32_t slept = s_sleep_ms + s_stop_ms;
  uint32_t run = (win > slept) ? (win - slept) : 0U;
  const uint32_t fast = (s_fast_ms < run) ? s_fast_ms : run;
  const uint32_t p_run = permille(run, win);
  const uint32_t p_fast = permille(fast, win);
  const uint32_t p_sleep = permille(s_sleep_ms, win);
  const uint32_t p_stop = permille(s_stop_ms, win);
  const uint32_t prev_log = s_log_ms;
  const uint32_t t0 = HAL_GetTick();

  purrgo_log("Load: %lu.%lu s: run %lu.%lu%% (fast %lu.%lu%%), sleep %lu.%lu%%, stop2 %lu.%lu%%; wakes: stop2 %lu, sleep %lu, "
             "fast frames %lu; log %lu ms",
             (unsigned long)(win / 1000U), (unsigned long)((win % 1000U) / 100U), (unsigned long)(p_run / 10U),
             (unsigned long)(p_run % 10U), (unsigned long)(p_fast / 10U), (unsigned long)(p_fast % 10U),
             (unsigned long)(p_sleep / 10U), (unsigned long)(p_sleep % 10U), (unsigned long)(p_stop / 10U),
             (unsigned long)(p_stop % 10U), (unsigned long)s_stop_n, (unsigned long)s_sleep_n, (unsigned long)s_fast_n,
             (unsigned long)prev_log);

  /* Печать идёт в run следующего окна: учитываем её отдельно, окно начинается после неё. */
  s_log_ms = HAL_GetTick() - t0;
  s_win_start = HAL_GetTick();
  s_sleep_ms = 0U;
  s_stop_ms = 0U;
  s_fast_ms = 0U;
  s_sleep_n = 0U;
  s_stop_n = 0U;
  s_fast_n = 0U;
}

#endif /* PURRGO_LOAD_PROFILE */
