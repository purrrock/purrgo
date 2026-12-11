/*
 * Драйвер E-Ink HAT. См. eink.h. Перенесён и упрощён из stm32/port/display/display_eink.c (шаг 9.1.7): только полное
 * обновление в двух режимах, сон HAT по простою, принудительное выключение аналога после обрыва операции.
 */
#include "eink.h"

#include <string.h>

#include "epd4g.h"
#include "epd4g_bw.h"
#include "hat_power.h"
#include "log.h"
#include "main.h"
#include "watchdog.h"

/* Полное обновление в 4 gray: FAST ~3 с, DEEP ~5 с. В 1 bit: NORMAL ~2 с (температурная компенсация), FAST ~1 с. */
#ifndef PURRGO_EINK_GRAY_FULL_MODE
#define PURRGO_EINK_GRAY_FULL_MODE EPD4G_FULL_FAST
#endif
#ifndef PURRGO_EINK_MONO_FULL_MODE
#define PURRGO_EINK_MONO_FULL_MODE EPD4G_BW_NORMAL
#endif

typedef enum { OP_NONE, OP_INIT, OP_FULL, OP_POWEROFF, OP_FORCEOFF } eink_op_t;
typedef enum { HW_OFF, HW_GRAY, HW_MONO } eink_hw_t;

static const uint8_t *s_fb;
static display_mode_t s_target_mode = DISPLAY_MODE_GRAY4;

/* Запрос. */
static bool s_req_full;

/* Панель. */
static eink_hw_t s_hw = HW_OFF;   /* в каком режиме инициализирована */
static bool s_ram_lost;           /* HAT спал: RAM контроллера потеряна, нужен init */
static bool s_analog_unsure;      /* операция оборвана (epd4g_abort()): аналог мог остаться включённым */

/* Выполняемая операция. */
static eink_op_t s_op = OP_NONE;
static display_mode_t s_op_mode;
static uint32_t s_idle_since;
static uint32_t s_retry_at;
static bool s_have_retry;
static uint8_t s_failures;
static bool s_failed;

static bool time_reached(uint32_t now, uint32_t t)
{
  return (int32_t)(now - t) >= 0;
}

static const char *op_name(eink_op_t op)
{
  switch (op)
  {
    case OP_INIT:     return "init";
    case OP_FULL:     return "full";
    case OP_POWEROFF: return "power-off";
    case OP_FORCEOFF: return "force-off";
    default:          return "none";
  }
}

static void invalidate_panel(void)
{
  s_hw = HW_OFF;
  s_ram_lost = false;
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

static void hat_sleep(const char *why)
{
  if (purrgo_hat_asleep())
  {
    return;
  }
  purrgo_hat_sleep_lines();
  purrgo_log("E-Ink: HAT sleep (%s)", why);
}

static void hat_wake(void)
{
  if (!purrgo_hat_asleep())
  {
    return;
  }
  purrgo_hat_wake_lines();
}

static void op_done(int rc, uint32_t now)
{
  const eink_op_t op = s_op;

  s_op = OP_NONE;
  s_idle_since = now;

  if (op == OP_FORCEOFF)
  {
    /* Аналог выключен принудительно. Линии гасим: следующий запрос их вернёт. */
    s_analog_unsure = false;
    hat_sleep("force-off");
    if (rc != EPD4G_OK)
    {
      purrgo_log("E-Ink: analog force power-off failed, rc=%d", rc);
    }
    return;
  }

  if (rc != EPD4G_OK)
  {
    purrgo_log("E-Ink: %s failed, rc=%d, panel will be re-initialised", op_name(op), rc);
    panel_abort();
    invalidate_panel();
    if (op == OP_INIT || op == OP_FULL)
    {
      if (++s_failures >= PURRGO_EINK_MAX_FAILURES)
      {
        s_req_full = false;   /* дальше без повторов: решение об отказе дисплея - шаг 9.1.18 */
        s_failed = true;
        s_failures = 0U;
        purrgo_log("E-Ink: giving up after %u failures", (unsigned)PURRGO_EINK_MAX_FAILURES);
      }
      else
      {
        s_req_full = true;
        s_retry_at = now + PURRGO_EINK_RETRY_DELAY_MS;
        s_have_retry = true;
      }
    }
    return;
  }

  switch (op)
  {
    case OP_INIT:
      s_hw = (s_op_mode == DISPLAY_MODE_GRAY4) ? HW_GRAY : HW_MONO;
      s_ram_lost = false;
      break;
    case OP_FULL:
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

/* Взять запрос и запустить следующий шаг (init или полное обновление). Библиотека свободна. */
static void start_next(uint32_t now)
{
  if (!s_req_full)
  {
    return;
  }
  if (s_have_retry && !time_reached(now, s_retry_at))
  {
    return;
  }
  s_have_retry = false;

  /* Линии HAT возвращаем всегда: до init (он делает сброс панели) её никто не трогает. */
  hat_wake();

  const display_mode_t mode = s_target_mode;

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
    s_req_full = false;   /* кадр зафиксирован: данные берутся из framebuffer, пока purrgo_eink_data_busy() */
  }
  op_started(OP_FULL, mode, rc, now);
}

/* Пора усыплять HAT: панель инициализирована и не спит, запросов нет, простой достаточный. */
static bool hat_sleep_due(uint32_t now)
{
  return !s_req_full && (s_hw != HW_OFF) && !s_ram_lost && time_reached(now, s_idle_since + PURRGO_EINK_SLEEP_AFTER_MS);
}

void purrgo_eink_init(const uint8_t *framebuffer)
{
  s_fb = framebuffer;
  s_req_full = false;
  s_op = OP_NONE;
  s_have_retry = false;
  s_analog_unsure = false;
  s_failures = 0U;
  s_failed = false;
  s_idle_since = HAL_GetTick();
  invalidate_panel();
  /* Делитель SPI1 считает hat_power.c (purrgo_hat_wake_lines(): не быстрее 10 МГц от фактической частоты PCLK2). */
}

void purrgo_eink_set_mode(display_mode_t mode)
{
  if (mode != s_target_mode)
  {
    s_target_mode = mode;
    s_req_full = true;   /* смена режима панели - только полным обновлением */
    s_failed = false;
  }
}

void purrgo_eink_request_full(void)
{
  s_req_full = true;
  s_failed = false;
}

void purrgo_eink_poll(void)
{
  const uint32_t now = HAL_GetTick();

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
  if (s_analog_unsure)
  {
    return 0U;
  }

  uint32_t ms = epd4g_wait_hint(&busy_flag);   /* ожидание таймера библиотеки, BUSY или автоотключение питания */

  if (on_busy != NULL)
  {
    *on_busy = (busy_flag != 0);
  }
  if (s_op != OP_NONE && !epd4g_is_busy())
  {
    return 0U;   /* операция закончилась, op_done() ещё не вызывался */
  }
  if (s_req_full && s_op == OP_NONE)
  {
    if (!s_have_retry)
    {
      return 0U;
    }
    const int32_t left = (int32_t)(s_retry_at - now);
    const uint32_t retry_ms = (left < 1) ? 0U : (uint32_t)left;

    if (retry_ms < ms)
    {
      ms = retry_ms;
    }
  }
  else if (s_op == OP_NONE && s_hw != HW_OFF && !s_ram_lost)
  {
    /* Панель инициализирована, HAT не спит: ждём срок сна. */
    const int32_t left = (int32_t)(s_idle_since + PURRGO_EINK_SLEEP_AFTER_MS - now);
    const uint32_t sleep_ms = (left < 1) ? 0U : (uint32_t)left;

    if (sleep_ms < ms)
    {
      ms = sleep_ms;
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
  return s_req_full || (s_op != OP_NONE);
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
      purrgo_log("E-Ink: wait timeout");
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
  (void)purrgo_eink_wait();

  /* Дождаться и обычных заданий библиотеки (автоотключение аналога), которых purrgo_eink_is_busy() не видит. */
  (void)epd4g_wait();
  s_op = OP_NONE;

  if (s_analog_unsure)
  {
    (void)epd4g_force_power_off();   /* блокирующе: линии HAT гасим только после выключения аналога */
    s_analog_unsure = false;
  }
  else if (s_hw != HW_OFF && !purrgo_hat_asleep())
  {
    (void)epd4g_power_off();         /* ничего не шлёт, если аналог уже выключен */
  }
  hat_sleep("display_sleep");
  s_ram_lost = true;
  s_idle_since = HAL_GetTick();
}
