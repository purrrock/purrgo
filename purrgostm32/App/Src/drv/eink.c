/*
 * Драйвер E-Ink HAT. См. eink.h. Перенесён и упрощён из stm32/port/display/display_eink.c: полное и частичное
 * обновление в двух режимах, сон HAT по простою с контролем, принудительное выключение аналога после обрыва операции.
 * Шаг 9.1.7: полное обновление и сон HAT. Шаг 9.1.8: частичные обновления, автозамена на полное, контроль сна HAT.
 */
#include "eink.h"

#include <string.h>

#include "epd4g.h"
#include "epd4g_bw.h"
#include "purrgo/hw_fault.h"

#include "hat_power.h"
#include "log.h"
#include "main.h"
#include "node_port.h"
#include "watchdog.h"

/* Полное обновление в 4 gray: FAST ~3 с, DEEP ~5 с. В 1 bit: NORMAL ~2 с (температурная компенсация), FAST ~1 с. */
#ifndef PURRGO_EINK_GRAY_FULL_MODE
#define PURRGO_EINK_GRAY_FULL_MODE EPD4G_FULL_FAST
#endif
#ifndef PURRGO_EINK_MONO_FULL_MODE
#define PURRGO_EINK_MONO_FULL_MODE EPD4G_BW_NORMAL
#endif

typedef enum { OP_NONE, OP_INIT, OP_FULL, OP_PARTIAL, OP_POWEROFF, OP_FORCEOFF } eink_op_t;
typedef enum { HW_OFF, HW_GRAY, HW_MONO } eink_hw_t;

static const uint8_t *s_fb;
static uint8_t s_prev[EPD4G_FB_BYTES];   /* что сейчас на панели: нужно 4 gray для diff и 1 bit для restore после сна HAT */
static display_mode_t s_target_mode = DISPLAY_MODE_GRAY4;

/* Запрос. */
static bool s_req_full;
static bool s_req_region;
static int16_t s_rx0, s_ry0, s_rx1, s_ry1;   /* границы включительно */

/* Панель. */
static eink_hw_t s_hw = HW_OFF;   /* в каком режиме инициализирована */
static bool s_ram_lost;           /* HAT спал: RAM контроллера потеряна, нужен init (4 gray) или restore (1 bit) */
static bool s_analog_unsure;      /* операция оборвана (epd4g_abort()): аналог мог остаться включённым */
static bool s_img_valid;          /* на панели известная картинка режима s_img_mode (она же в s_prev) */
static display_mode_t s_img_mode;

/* Выполняемая операция. */
static eink_op_t s_op = OP_NONE;
static display_mode_t s_op_mode;
static uint32_t s_idle_since;
static uint32_t s_retry_at;
static bool s_have_retry;
static uint8_t s_failures;
static bool s_failed;

/*
 * Шаг 9.1.19: дисплей признан неисправным (purrgo/hw_health.h). После последней попытки показать причину панель отключается
 * насовсем (до перезапуска прибора): операция прервана, запросы сняты, HAT спит, новые обновления игнорируются.
 *   s_disable_pending    отключение заказано; панель отключается, когда последний кадр прошёл и HAT заснул, когда последняя
 *                        попытка не удалась, либо по сроку s_disable_deadline;
 *   s_disable_not_before раньше этого момента не отключать: ядро ещё не успело заказать кадр с причиной (заказ идёт после
 *                        решения о неисправности).
 */
#define EINK_DISABLE_GRACE_MS    500U
#define EINK_DISABLE_DEADLINE_MS 45000U
static bool s_disabled;
static bool s_disable_pending;
static uint32_t s_disable_not_before;
static uint32_t s_disable_deadline;

/* Контроль сна HAT (hat_sleep(), hat_wake(), log_stats()). */
static uint32_t s_hat_t0;          /* момент последней смены состояния HAT, HAL_GetTick() */
static uint32_t s_hat_awake_ms;    /* всего не спал, мс (без текущего интервала) */
static uint32_t s_hat_asleep_ms;   /* всего спал, мс (без текущего интервала) */
static uint32_t s_hat_wakes;       /* сколько раз просыпался */

static bool time_reached(uint32_t now, uint32_t t)
{
  return (int32_t)(now - t) >= 0;
}

/* Сколько осталось до момента t (0 - уже наступил). */
static uint32_t left_ms(uint32_t now, uint32_t t)
{
  return time_reached(now, t) ? 0U : (uint32_t)(t - now);
}

static const char *op_name(eink_op_t op)
{
  switch (op)
  {
    case OP_INIT:     return "init";
    case OP_FULL:     return "full";
    case OP_PARTIAL:  return "partial";
    case OP_POWEROFF: return "power-off";
    case OP_FORCEOFF: return "force-off";
    default:          return "none";
  }
}

static bool request_pending(void)
{
  return s_req_full || s_req_region;
}

/*
 * Контроль сна HAT. Сон HAT (RST = 0, линии в 0 / analog) наступает сам, когда панель простаивает, но снаружи это видно
 * только по току. Поэтому каждая смена состояния идёт в лог, вместе с тем, сколько HAT не спал, и суммарной статистикой.
 */
static void hat_sleep(const char *why)
{
  if (purrgo_hat_asleep())
  {
    return;
  }
  const uint32_t now = HAL_GetTick();
  const uint32_t awake = now - s_hat_t0;

  purrgo_hat_sleep_lines();
  s_hat_awake_ms += awake;
  s_hat_t0 = now;
  purrgo_log("E-Ink: HAT sleep (%s), was awake %lu ms; total awake %lu s, asleep %lu s, wakes %lu", why,
             (unsigned long)awake, (unsigned long)(s_hat_awake_ms / 1000U), (unsigned long)(s_hat_asleep_ms / 1000U),
             (unsigned long)s_hat_wakes);
}

static void hat_wake(void)
{
  if (!purrgo_hat_asleep())
  {
    return;
  }
  const uint32_t now = HAL_GetTick();
  const uint32_t asleep = now - s_hat_t0;

  purrgo_hat_wake_lines();
  s_hat_asleep_ms += asleep;
  s_hat_t0 = now;
  s_hat_wakes++;
  purrgo_log("E-Ink: HAT wake, was asleep %lu ms", (unsigned long)asleep);
}

void purrgo_eink_log_stats(void)
{
  const uint32_t cur = HAL_GetTick() - s_hat_t0;
  const bool asleep = purrgo_hat_asleep();

  purrgo_log("E-Ink: HAT %s for %lu ms; total awake %lu ms, asleep %lu ms, wakes %lu",
             asleep ? "asleep" : "awake", (unsigned long)cur,
             (unsigned long)(s_hat_awake_ms + (asleep ? 0U : cur)),
             (unsigned long)(s_hat_asleep_ms + (asleep ? cur : 0U)), (unsigned long)s_hat_wakes);
}

static void invalidate_panel(void)
{
  s_hw = HW_OFF;
  s_ram_lost = false;
  s_img_valid = false;
}

/*
 * Оборвать операцию библиотеки. epd4g_abort() забывает, что аналог включён, но саму панель не трогает: аналог остаётся
 * включённым, а обычный epd4g_power_off() после этого ничего не пошлёт. Поэтому до сна HAT аналог выключается
 * принудительно (s_analog_unsure). Если HAT уже спит, аналог был выключен до сна, и принудительное выключение не нужно.
 */
static void panel_abort(void)
{
  epd4g_abort();
  s_analog_unsure = !purrgo_hat_asleep();
}

/* Отключить панель: операция прервана, запросы сняты, HAT в сон; обновления больше не запускаются. */
static void disable_now(void)
{
  panel_abort();
  if (s_analog_unsure)
  {
    /* Блокирующе: линии HAT гасим только после выключения аналога. Ошибка (панель не отвечает) здесь уже неважна: дисплей
     * отключается насовсем, а RST = 0 - последнее средство. */
    (void)epd4g_force_power_off();
    s_analog_unsure = false;
  }
  s_op = OP_NONE;
  s_req_full = false;
  s_req_region = false;
  s_have_retry = false;
  s_failed = false;
  invalidate_panel();
  hat_sleep("disabled");
  s_disabled = true;
  s_disable_pending = false;
  purrgo_log("E-Ink: display switched off after a fault");
}

static bool disable_due(uint32_t now)
{
  if (time_reached(now, s_disable_deadline))
  {
    return true;
  }
  return time_reached(now, s_disable_not_before) && !request_pending() && (s_op == OP_NONE) && !epd4g_is_busy() &&
         (purrgo_hat_asleep() || (s_hw == HW_OFF));
}

static void op_done(int rc, uint32_t now)
{
  const eink_op_t op = s_op;

#if (PURRGO_STAGE9_FAULT_INJECT) & PURRGO_FAULT_INJECT_DISPLAY
  if ((op == OP_INIT) || (op == OP_FULL) || (op == OP_PARTIAL))
  {
    rc = EPD4G_ERR_IO;   /* имитация отказа панели */
  }
#endif

  s_op = OP_NONE;
  s_idle_since = now;

  if (op == OP_FORCEOFF)
  {
    /* Аналог выключен принудительно. Линии гасим: следующий запрос их вернёт. Повтор прерванной операции ещё впереди. */
    s_analog_unsure = false;
    hat_sleep("force-off");
    if (rc != EPD4G_OK)
    {
      purrgo_hw_fault(PURRGO_HWF_DISPLAY, "E-Ink analog power-off failed, rc=%d", rc);
    }
    return;
  }

  if (rc != EPD4G_OK)
  {
    purrgo_hw_fault(PURRGO_HWF_DISPLAY, "E-Ink op %s failed, rc=%d, panel will be re-initialised", op_name(op), rc);
    panel_abort();
    invalidate_panel();
    if (op == OP_INIT || op == OP_FULL || op == OP_PARTIAL)
    {
      if (++s_failures >= PURRGO_EINK_MAX_FAILURES)
      {
        /* Страховка: решение об отказе принимает hw_health (4 сбоя за 2 минуты), здесь повторы просто прекращаются. */
        s_req_full = false;
        s_req_region = false;
        s_failed = true;
        s_failures = 0U;
        purrgo_log("E-Ink: giving up after %u failures", (unsigned)PURRGO_EINK_MAX_FAILURES);
      }
      else
      {
        s_req_full = true;   /* кадр на панель не попал (флаги запроса сняты при старте): повторить полным */
        s_retry_at = now + PURRGO_EINK_RETRY_DELAY_MS;
        s_have_retry = true;
      }
    }
    if (s_disable_pending && time_reached(now, s_disable_not_before))
    {
      disable_now();   /* последняя попытка показать причину не удалась */
    }
    return;
  }
  purrgo_hw_fault_clear(PURRGO_HWF_DISPLAY);   /* операция панели прошла: эпизод сбоя закончен */

  switch (op)
  {
    case OP_INIT:
      s_hw = (s_op_mode == DISPLAY_MODE_GRAY4) ? HW_GRAY : HW_MONO;
      s_ram_lost = false;
      break;
    case OP_FULL:
    case OP_PARTIAL:
      s_failures = 0U;
      break;
    case OP_POWEROFF:
      /* Аналог выключен: HAT можно усыпить. Картинка на панели остаётся, RAM контроллера - нет. */
      hat_sleep("idle");
      s_ram_lost = true;
      break;
    default:
      break;
  }
}

/* Запуск операции; rc != OK - сразу ошибка, !busy после OK - завершилась мгновенно. */
static void op_started(eink_op_t op, display_mode_t mode, int rc, uint32_t now)
{
  s_op = op;
  s_op_mode = mode;
  if (rc != EPD4G_OK || !epd4g_is_busy())
  {
    op_done(rc, now);
  }
}

static bool awake_for(display_mode_t mode)
{
  return !s_ram_lost && ((mode == DISPLAY_MODE_GRAY4) ? (s_hw == HW_GRAY) : (s_hw == HW_MONO));
}

/*
 * 1 bit: в s_prev попадает то, что реально показано на стекле. Частичное обновление меняет окно r, расширенное по X до
 * 8 пикселей (одна колонка контроллера - 8 пикселей = 2 байта кадра 2 bpp); остальное в s_prev не трогаем: в s_fb оно
 * могло измениться без запроса обновления.
 */
static void mono_shown_update(const epd4g_rect_t *r)
{
  const int x0 = (r->x0 & ~7) / 4;   /* первый байт строки (4 пикселя на байт) */
  const int x1 = (r->x1 | 7) / 4;
  const int last = EPD4G_WIDTH / 4 - 1;
  const int xe = (x1 > last) ? last : x1;

  for (int y = r->y0; y <= r->y1; y++)
  {
    const size_t o = (size_t)y * (EPD4G_WIDTH / 4) + (size_t)x0;

    memcpy(&s_prev[o], &s_fb[o], (size_t)(xe - x0 + 1));
  }
}

/* Взять запрос и запустить следующий шаг (init, полное или частичное обновление). Библиотека свободна. */
static void start_next(uint32_t now)
{
  if (!request_pending())
  {
    return;
  }
  if (s_have_retry && !time_reached(now, s_retry_at))
  {
    return;
  }
  s_have_retry = false;

  /* Линии HAT возвращаем всегда: до init / restore (они делают сброс панели) её никто не трогает. */
  hat_wake();

  const display_mode_t mode = s_target_mode;
  /* Лимит частичных подряд здесь не проверяется: его контролирует epd4g. */
  const bool need_full = s_req_full || !s_img_valid || (s_img_mode != mode);

  if (need_full)
  {
    if (!awake_for(mode))
    {
      const int rc = (mode == DISPLAY_MODE_GRAY4) ? epd4g_start_init() : epd4g_start_bw_init(PURRGO_EINK_MONO_FULL_MODE);

      op_started(OP_INIT, mode, rc, now);
      return;
    }

    const int rc = (mode == DISPLAY_MODE_GRAY4) ? epd4g_start_full(s_fb, PURRGO_EINK_GRAY_FULL_MODE)
                                                : epd4g_start_bw_full(s_fb, EPD4G_SRC_2BPP, PURRGO_EINK_MONO_FULL_MODE);

    if (rc == EPD4G_OK)
    {
      /* Кадр зафиксирован: данные берутся из s_fb, пока purrgo_eink_data_busy(). */
      memcpy(s_prev, s_fb, sizeof(s_prev));
      s_req_full = false;
      s_req_region = false;
      s_img_valid = true;
      s_img_mode = mode;
    }
    op_started(OP_FULL, mode, rc, now);
    return;
  }

  /* Частичное обновление: картинка этого режима на панели известна. */
  if (mode == DISPLAY_MODE_GRAY4)
  {
    if (!awake_for(mode))
    {
      op_started(OP_INIT, mode, epd4g_start_init(), now);
      return;
    }

    uint32_t changed = 0U;
    const int rc = epd4g_start_partial_diff(s_prev, s_fb, NULL, &changed);

    if (rc == EPD4G_OK)
    {
      s_req_region = false;
      if (changed != 0U)
      {
        /* Если лимит исчерпан, библиотека выполнит полное обновление этого же кадра: на панели в любом случае будет s_fb. */
        memcpy(s_prev, s_fb, sizeof(s_prev));
      }
      /* При changed == 0 библиотека ставит пустое задание (epd4g_start_noop()): оно завершается в следующем epd4g_poll().
       * Его нужно довести до конца, иначе библиотека останется занятой и следующий start вернёт EPD4G_ERR_BUSY:
       * это делает op_started() / purrgo_eink_poll(). */
    }
    op_started(OP_PARTIAL, mode, rc, now);
  }
  else
  {
    if (!awake_for(mode))
    {
      /* HAT спал: init и картинка, которая сейчас на стекле (s_prev), в обе плоскости RAM, без вспышки. */
      op_started(OP_INIT, mode, epd4g_start_bw_restore(s_prev, EPD4G_SRC_2BPP), now);
      return;
    }

    const epd4g_rect_t r = {s_rx0, s_ry0, s_rx1, s_ry1};
    const int full_due = epd4g_full_due();   /* лимит исчерпан: библиотека обновит полным весь кадр */
    const int rc = epd4g_start_bw_partial(s_fb, EPD4G_SRC_2BPP, &r);

    if (rc == EPD4G_OK)
    {
      s_req_region = false;
      if (full_due != 0)
      {
        memcpy(s_prev, s_fb, sizeof(s_prev));
      }
      else
      {
        mono_shown_update(&r);
      }
    }
    op_started(OP_PARTIAL, mode, rc, now);
  }
}

/* Пора усыплять HAT: панель инициализирована и не спит, запросов нет, простой достаточный. */
static bool hat_sleep_due(uint32_t now)
{
  return !request_pending() && (s_hw != HW_OFF) && !s_ram_lost && time_reached(now, s_idle_since + PURRGO_EINK_SLEEP_AFTER_MS);
}

/* Срок страховки сна HAT (см. PURRGO_EINK_HAT_WATCHDOG_MS в eink.h). */
static uint32_t hat_watchdog_at(void)
{
  return s_idle_since + PURRGO_EINK_SLEEP_AFTER_MS + PURRGO_EINK_HAT_WATCHDOG_MS;
}

static bool hat_watchdog_due(uint32_t now)
{
  return !purrgo_hat_asleep() && (s_op == OP_NONE) && !s_analog_unsure && !request_pending() &&
         time_reached(now, hat_watchdog_at());
}

void purrgo_eink_init(const uint8_t *framebuffer)
{
  s_fb = framebuffer;
  memset(s_prev, 0, sizeof(s_prev));
  s_req_full = false;
  s_req_region = false;
  s_op = OP_NONE;
  s_have_retry = false;
  s_analog_unsure = false;
  s_failures = 0U;
  s_failed = false;
  s_disabled = false;
  s_disable_pending = false;
  s_idle_since = HAL_GetTick();
  s_hat_t0 = s_idle_since;   /* HAT к этому моменту уже спит (main.c: purrgo_hat_sleep_lines() при старте) */
  s_hat_awake_ms = 0U;
  s_hat_asleep_ms = 0U;
  s_hat_wakes = 0U;
  invalidate_panel();
  epd4g_set_partials_before_full(PURRGO_EINK_GRAY_PARTIALS_BEFORE_FULL, PURRGO_EINK_MONO_PARTIALS_BEFORE_FULL);
  /* Делитель SPI1 считает hat_power.c (purrgo_hat_wake_lines(): не быстрее 10 МГц от фактической частоты PCLK2). */
}

void purrgo_eink_set_mode(display_mode_t mode)
{
  if (s_disabled)
  {
    return;
  }
  if (mode != s_target_mode)
  {
    s_target_mode = mode;
    s_req_full = true;   /* смена режима панели - только полным обновлением */
    s_failed = false;
  }
}

void purrgo_eink_request_full(void)
{
  if (s_disabled)
  {
    return;
  }
  s_req_full = true;
  s_failed = false;
}

void purrgo_eink_request_region(int16_t x, int16_t y, int16_t w, int16_t h)
{
  if (s_disabled || w <= 0 || h <= 0)
  {
    return;
  }
  const int16_t x1 = (int16_t)(x + w - 1);
  const int16_t y1 = (int16_t)(y + h - 1);

  s_failed = false;
  if (!s_req_region)
  {
    s_rx0 = x;
    s_ry0 = y;
    s_rx1 = x1;
    s_ry1 = y1;
    s_req_region = true;
    return;
  }
  if (x < s_rx0)
  {
    s_rx0 = x;
  }
  if (y < s_ry0)
  {
    s_ry0 = y;
  }
  if (x1 > s_rx1)
  {
    s_rx1 = x1;
  }
  if (y1 > s_ry1)
  {
    s_ry1 = y1;
  }
}

uint8_t purrgo_eink_partial_count(void)
{
  const unsigned n = epd4g_partials_since_full();

  return (uint8_t)((n > 255U) ? 255U : n);
}

void purrgo_eink_poll(void)
{
  const uint32_t now = HAL_GetTick();

  if (s_disabled)
  {
    return;
  }
  if (s_disable_pending && disable_due(now))
  {
    disable_now();
    return;
  }

  /*
   * epd4g_poll() вызывается всегда, не только при своей операции: именно он запускает автоматическое выключение
   * питания панели после простоя (EPD4G_AUTO_POWEROFF_MS). Это обычное задание (~0.3 с, epd4g_is_busy() == 1,
   * молчаливое: epd4g_result() не меняется), и пока оно идёт, любой epd4g_start_*() вернул бы EPD4G_ERR_BUSY.
   */
  (void)epd4g_poll();
  if (epd4g_is_busy())
  {
    return;
  }
  if (s_op != OP_NONE)
  {
    op_done(epd4g_result(), now);
  }

  /* Операция оборвана: аналог выключаем принудительно, до повтора и до сна HAT. */
  if (s_analog_unsure)
  {
    op_started(OP_FORCEOFF, s_target_mode, epd4g_start_force_power_off(), now);
    return;
  }

  start_next(now);
  if (s_op != OP_NONE)
  {
    return;
  }

  /* Простой: сон HAT (питание аналога уже снял epd4g; OP_POWEROFF это проверяет и при выключенном аналоге ничего не шлёт). */
  if (hat_sleep_due(now))
  {
    op_started(OP_POWEROFF, s_target_mode, epd4g_start_power_off(), now);
    return;
  }

  /*
   * Страховка от неучтённого состояния: HAT не спит, запросов и операций нет, а hat_sleep_due() сон так и не назначил
   * (например s_hw == HW_OFF при бодрствующем HAT). Принудительный сон: аналог выключается через OP_FORCEOFF, картинка
   * на панели остаётся (s_img_valid не трогаем), следующий запрос начнётся с init / restore.
   */
  if (hat_watchdog_due(now))
  {
    purrgo_log("E-Ink: WARN HAT awake in idle for %lu ms (hw=%d ram_lost=%d), forcing sleep",
               (unsigned long)(now - s_idle_since), (int)s_hw, (int)s_ram_lost);
    s_analog_unsure = true;
    s_hw = HW_OFF;
  }
}

uint32_t purrgo_eink_wait_ms(bool *on_busy)
{
  const uint32_t now = HAL_GetTick();
  int busy_flag = 0;

  if (on_busy != NULL)
  {
    *on_busy = false;
  }
  if (s_disabled)
  {
    return PURRGO_EINK_WAIT_FOREVER;
  }
  if (s_analog_unsure)
  {
    return 0U;
  }

  /* Ожидание таймера библиотеки, BUSY или автоотключение питания. */
  uint32_t ms = epd4g_wait_hint(&busy_flag);

  if (on_busy != NULL)
  {
    *on_busy = (busy_flag != 0);
  }
  if (epd4g_is_busy())
  {
    return ms;   /* задание в библиотеке знает, чего ждёт */
  }
  if (s_op != OP_NONE)
  {
    return 0U;   /* операция закончилась, op_done() ещё не вызывался */
  }

  if (request_pending())
  {
    if (!s_have_retry)
    {
      return 0U;   /* start_next() запустит операцию в ближайшем poll */
    }
    const uint32_t retry_ms = left_ms(now, s_retry_at);

    return (retry_ms < ms) ? retry_ms : ms;
  }

  /* Простой: срок сна HAT. */
  if ((s_hw != HW_OFF) && !s_ram_lost)
  {
    const uint32_t sleep_ms = left_ms(now, s_idle_since + PURRGO_EINK_SLEEP_AFTER_MS);

    if (sleep_ms < ms)
    {
      ms = sleep_ms;
    }
  }

  /* Страховка сна HAT: проснуться к её сроку, даже если сон HAT не назначен. */
  if (!purrgo_hat_asleep())
  {
    const uint32_t wd_ms = left_ms(now, hat_watchdog_at());

    if (wd_ms < ms)
    {
      ms = wd_ms;
    }
  }

  /* Шаг 9.1.19: срок отключения неисправной панели. */
  if (s_disable_pending)
  {
    const uint32_t disable_ms = left_ms(now, s_disable_deadline);

    if (disable_ms < ms)
    {
      ms = disable_ms;
    }
  }
  return ms;
}

bool purrgo_eink_data_busy(void)
{
  return epd4g_data_busy() != 0;
}

bool purrgo_eink_is_busy(void)
{
  return request_pending() || (s_op != OP_NONE);
}

bool purrgo_eink_failed(void)
{
  return s_failed;
}

bool purrgo_eink_wait(void)
{
  const uint32_t t0 = HAL_GetTick();

  while (purrgo_eink_is_busy() || s_analog_unsure)
  {
    if ((uint32_t)(HAL_GetTick() - t0) > PURRGO_EINK_WAIT_LIMIT_MS)
    {
      purrgo_hw_fault(PURRGO_HWF_DISPLAY, "E-Ink wait timeout, dropping pending update");
      panel_abort();
      s_op = OP_NONE;
      s_req_full = false;
      s_req_region = false;
      s_have_retry = false;
      invalidate_panel();
      return false;
    }
    purrgo_iwdg_refresh();   /* ожидание до 30 с, IWDG - 32 с (пусто, пока не запущен) */
    purrgo_eink_poll();
    if (purrgo_eink_wait_ms(NULL) != 0U)
    {
      HAL_Delay(1);
    }
  }
  return !s_failed;
}

void purrgo_eink_sleep(void)
{
  if (s_disabled)
  {
    return;   /* панель уже отключена, HAT спит */
  }
  (void)purrgo_eink_wait();

  /* Дождаться и обычных заданий библиотеки (автоотключение аналога), которых purrgo_eink_is_busy() не видит. */
  (void)epd4g_wait();
  s_op = OP_NONE;

  if (s_analog_unsure)
  {
    /* Блокирующе: линии HAT гасим только после выключения аналога. */
    if (epd4g_force_power_off() == EPD4G_OK)
    {
      s_analog_unsure = false;
      hat_sleep("display_sleep, forced");
      s_ram_lost = true;
    }
  }
  else if (s_hw != HW_OFF && !s_ram_lost)
  {
    if (epd4g_power_off() == EPD4G_OK)   /* ничего не шлёт, если аналог уже выключен */
    {
      hat_sleep("display_sleep");
      s_ram_lost = true;
    }
  }

  /*
   * Страховка: HAT всё ещё не спит (power_off не прошёл, панель не была инициализирована, состояние не сходится).
   * Аналог выключаем принудительно и усыпляем HAT в любом случае: прибор выключается, а бодрствующий HAT - это 2 мА и
   * (если аналог остался включённым) риск для панели.
   */
  if (!purrgo_hat_asleep())
  {
    purrgo_log("E-Ink: WARN HAT awake at display_sleep (hw=%d ram_lost=%d analog_unsure=%d), forcing sleep", (int)s_hw,
               (int)s_ram_lost, (int)s_analog_unsure);
    (void)epd4g_force_power_off();   /* при ошибке RST = 0 - последнее средство */
    s_analog_unsure = false;
    hat_sleep("display_sleep, fallback");
    s_ram_lost = true;
  }
  s_idle_since = HAL_GetTick();
}

void purrgo_eink_disable_on_fault(void)
{
  if (s_disabled || s_disable_pending)
  {
    return;
  }

  const uint32_t now = HAL_GetTick();

  s_disable_pending = true;
  s_disable_not_before = now + EINK_DISABLE_GRACE_MS;
  s_disable_deadline = now + EINK_DISABLE_DEADLINE_MS;
}

bool purrgo_eink_is_disabled(void)
{
  return s_disabled;
}

void purrgo_eink_hat_off_after_reset(void)
{
  /* После аварийного сброса аналог мог остаться включённым (обновление прервано), библиотека об этом не знает. Линии HAT
   * возвращаются (SPI1 включается с делителем по частоте шины), аналог выключается принудительно, и только потом линии гасятся.
   * При ошибке RST = 0 - последнее средство. */
  hat_wake();

  int rc = epd4g_force_power_off();

  if (rc != EPD4G_OK)
  {
    purrgo_log("E-Ink: forced analog off after reset failed (%d), retry", rc);
    rc = epd4g_force_power_off();
  }
  if (rc != EPD4G_OK)
  {
    purrgo_log("E-Ink: analog off after reset failed (%d), HAT is forced to sleep (RST = 0)", rc);
  }
  hat_sleep("after reset");
}
