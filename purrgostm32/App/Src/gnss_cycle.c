/*
 * Шаги 4.3-4.4: циклическое включение GNSS ключом и (по флагу) приём NMEA с определением типа старта.
 * Шаг 7.8: по флагу PURRGO_STAGE7_GNSS_DUTY окнами управляет автомат gnss_duty. См. gnss_cycle.h.
 */
#include "gnss_cycle.h"

#if PURRGO_STAGE4_GNSS_ON_S != 0

#include "gnss_power.h"
#include "log.h"
#include "main.h"

#include <string.h>

#if PURRGO_STAGE4_GNSS_RX
#include "gnss_probe.h"
#endif

#if PURRGO_STAGE7_GNSS_DUTY
#include "gnss_duty.h"
#include "ubx.h"

#if !(PURRGO_STAGE4_GNSS_RX) || !(PURRGO_STAGE7_GNSS_DMA) || !(PURRGO_STAGE7_GNSS_TX) || !(PURRGO_STAGE7_GNSS_MSGSET) || \
    !(PURRGO_STAGE7_GNSS_BBR)
#error "PURRGO_STAGE7_GNSS_DUTY needs PURRGO_STAGE4_GNSS_RX, PURRGO_STAGE7_GNSS_DMA, _TX, _MSGSET and _BBR = 1"
#endif
#if PURRGO_STAGE7_GNSS_PSM
#error "PURRGO_STAGE7_GNSS_DUTY and PURRGO_STAGE7_GNSS_PSM cannot be combined: PSMCT goes on only in continuous mode (PURRGO_STAGE7_GNSS_CONT)"
#endif
#endif

/* Цикл идёт (false до init и после единственного окна). */
static bool s_active;
#if !PURRGO_STAGE7_GNSS_DUTY
/* Срок следующего события, HAL_GetTick(). */
static uint32_t s_next_ms;
#endif
/* Номер окна. */
static uint32_t s_window;
/* Момент последнего выключения (0 - окон ещё не было). */
static uint32_t s_off_at_ms;
#if PURRGO_STAGE4_GNSS_RX
/* Момент EN = High в текущем окне. */
static uint32_t s_t0_ms;
#endif
#if PURRGO_STAGE7_GNSS_DUTY
static purrgo_gnss_duty_t s_duty;
/* Первый вызов автомата (purrgo_gnss_duty_start) ещё не сделан: он включает GNSS, поэтому выполняется из poll(). */
static bool s_duty_pending;
/*
 * fix_seq для автомата не должен уменьшаться между окнами, а счётчик PVT в результате пробы обнуляется с каждым
 * окном: сумма PVT закрытых окон + PVT открытого.
 */
static uint32_t s_pvt_base;
static bool s_window_open;
#endif

static void log_pins(const char *what)
{
  purrgo_log("GNSS #%lu: %s (GNSS_PWR=%d GNSS_EN=%d)", (unsigned long)s_window, what,
             (int)HAL_GPIO_ReadPin(GNSS_PWR_GPIO_Port, GNSS_PWR_Pin),
             (int)HAL_GPIO_ReadPin(GNSS_EN_GPIO_Port, GNSS_EN_Pin));
}

#if PURRGO_STAGE4_GNSS_RX
/* Время события в логе: мс от EN = High, -1 - не наступило. */
static long rel_ms(uint32_t t)
{
  return (t == PURRGO_PROBE_NEVER) ? -1L : (long)t;
}

/* Итог окна: тип старта и сырые данные для проверки глазами. */
static void report_window(const char *reason)
{
  const purrgo_gnss_probe_t *r = purrgo_gnss_probe_result();
  const char *start = "NOFIX";

  if (r->t_fix_ms != PURRGO_PROBE_NEVER)
  {
    start = (r->t_fix_ms <= (uint32_t)PURRGO_STAGE4_HOT_MS) ? "HOT" : "COLD";
  }
  const char *rtc = (r->date[0] == '\0') ? "?" : ((strcmp(r->date, "070321") == 0) ? "RESET" : "kept");

  purrgo_log("GNSS #%lu: %s (%s) fix=%ld ms sats=%u rtc=%s date=%s", (unsigned long)s_window, start, reason,
             rel_ms(r->t_fix_ms), (unsigned)r->sats, rtc, (r->date[0] != '\0') ? r->date : "-");
#if PURRGO_STAGE7_GNSS_STOP
  purrgo_log("GNSS #%lu: STOP2 entries=%lu sleep=%lu | LPDMA ht=%lu tc=%lu", (unsigned long)s_window,
             (unsigned long)r->stop_entries, (unsigned long)r->sleep_entries, (unsigned long)r->dma_ht,
             (unsigned long)r->dma_tc);
#endif
  purrgo_log("GNSS #%lu: first byte=%ld nmea=%ld date=%ld ms, CCIPR3=0x%08lX", (unsigned long)s_window,
             rel_ms(r->t_byte_ms), rel_ms(r->t_nmea_ms), rel_ms(r->t_date_ms), (unsigned long)RCC->CCIPR3);
  purrgo_log("GNSS #%lu: bytes=%lu ok=%lu bad=%lu rxerr=%lu lost=%lu", (unsigned long)s_window, (unsigned long)r->bytes,
             (unsigned long)r->sentences, (unsigned long)r->bad_sum, (unsigned long)r->rx_errors,
             (unsigned long)r->ring_lost);
  purrgo_log("RMC first: %s", (r->first_rmc[0] != '\0') ? r->first_rmc : "-");
  purrgo_log("RMC last: %s", (r->last_rmc[0] != '\0') ? r->last_rmc : "-");
  purrgo_log("GGA: %s", (r->first_gga[0] != '\0') ? r->first_gga : "-");
#if PURRGO_STAGE7_GNSS_TX
  purrgo_log("GNSS #%lu: TX sent=%u fail=%u MON-VER at %ld ms, VALSET at %ld ms", (unsigned long)s_window,
             (unsigned)r->tx_sent, (unsigned)r->tx_fail, rel_ms(r->t_tx_ms[0]), rel_ms(r->t_tx_ms[1]));
#if PURRGO_STAGE7_GNSS_PSM || PURRGO_STAGE7_GNSS_CONT
  purrgo_log("GNSS #%lu: PSM keys sent=%u fail=%u at %ld ms", (unsigned long)s_window, (unsigned)r->psm_tx_sent,
             (unsigned)r->psm_tx_fail, rel_ms(r->t_psm_ms));
  purrgo_log("GNSS #%lu: PSM states (NAV-PVT flags): off=%u en=%u acq=%u trk=%u opt=%u inact=%u", (unsigned long)s_window,
             (unsigned)r->psm_cnt[0], (unsigned)r->psm_cnt[1], (unsigned)r->psm_cnt[2], (unsigned)r->psm_cnt[3],
             (unsigned)r->psm_cnt[4], (unsigned)r->psm_cnt[5]);
#endif
#if PURRGO_STAGE7_GNSS_BBR
  purrgo_log("GNSS #%lu: CFG %s (TX sent=%u, first PVT %ld ms)", (unsigned long)s_window,
             (r->cfg_mode == PURRGO_CFG_KEPT) ? "KEPT in BBR (nothing sent)"
                                              : ((r->cfg_mode == PURRGO_CFG_RESENT) ? "RESENT (BBR lost)" : "SENT"),
             (unsigned)r->tx_sent, rel_ms(r->t_pvt_ms));
#endif
#if PURRGO_STAGE7_GNSS_MSGSET
  for (uint32_t i = 2U; i < PURRGO_PROBE_TX_STEPS; i++)
  {
    purrgo_log("GNSS #%lu: TX step %lu at %ld ms", (unsigned long)s_window, (unsigned long)i, rel_ms(r->t_tx_ms[i]));
  }
#endif
  purrgo_log("GNSS #%lu: UBX frames=%lu bad=%lu ack=%lu nak=%lu last_ack=%02X/%02X(%s)", (unsigned long)s_window,
             (unsigned long)r->ubx_frames, (unsigned long)r->ubx_bad, (unsigned long)r->ack, (unsigned long)r->nak,
             (unsigned)r->last_ack_cls, (unsigned)r->last_ack_id, r->last_ack_nak ? "NAK" : "ACK");
  purrgo_log("GNSS #%lu: PVT n=%lu first=%ld ms fix=%u flags=0x%02X sv=%u", (unsigned long)s_window,
             (unsigned long)r->pvt, rel_ms(r->t_pvt_ms), (unsigned)r->pvt_fix, (unsigned)r->pvt_flags,
             (unsigned)r->pvt_sv);
  purrgo_log("GNSS #%lu: TTFF NMEA fix=%ld | PVT time=%ld fix2d=%ld fix3d=%ld ms", (unsigned long)s_window,
             rel_ms(r->t_fix_ms), rel_ms(r->t_pvt_time_ms), rel_ms(r->t_pvt_fix_ms), rel_ms(r->t_pvt_3d_ms));
  purrgo_log("GNSS #%lu: PVT hAcc first=%ld last=%lu mm pDOP=%u.%02u valid=0x%02X", (unsigned long)s_window,
             (r->hacc_first_mm == 0xFFFFFFFFU) ? -1L : (long)r->hacc_first_mm, (unsigned long)r->hacc_last_mm,
             (unsigned)(r->pdop_last / 100U), (unsigned)(r->pdop_last % 100U), (unsigned)r->pvt_valid);
#if PURRGO_STAGE7_GNSS_MSGSET
  {
    /* Поток после NMEA off: байты с момента отправки ключа до конца окна. */
    /* Без отправки NMEA off в этом окне (KEPT) поток считается за всё окно. */
    const bool sent = (r->t_msgset_ms != PURRGO_PROBE_NEVER);
    const uint32_t span = sent ? (r->t_last_ms - r->t_msgset_ms) : r->t_last_ms;
    const uint32_t base = sent ? r->bytes_at_msgset : 0U;
    const uint32_t rate = (span != 0U) ? (uint32_t)(((r->bytes - base) * 1000ULL) / span) : 0U;

    purrgo_log("GNSS #%lu: MSGSET NMEA off at %ld ms, last NMEA at %ld ms, stream: %lu B in %lu ms = %lu B/s", (unsigned long)s_window,
               rel_ms(r->t_msgset_ms), rel_ms(r->t_nmea_last_ms), (unsigned long)(r->bytes - base),
               (unsigned long)span, (unsigned long)rate);
  }
#endif
  purrgo_log("VER: sw=%s", (r->ver_sw[0] != '\0') ? r->ver_sw : "-");
  for (uint32_t i = 0U; i < (sizeof r->ver_ext / sizeof r->ver_ext[0]); i += 2U)
  {
    if (r->ver_ext[i][0] != '\0')
    {
      purrgo_log("VER: %s | %s", r->ver_ext[i], r->ver_ext[i + 1U]);
    }
  }
#endif
}
#endif

static void start_window(void)
{
  const uint32_t pause_ms = (s_off_at_ms != 0U) ? (HAL_GetTick() - s_off_at_ms) : 0U;

  s_window++;
  purrgo_gnss_power_on();
#if PURRGO_STAGE4_GNSS_RX
  s_t0_ms = HAL_GetTick();
  purrgo_gnss_probe_start(s_t0_ms);
#endif
  if (s_off_at_ms != 0U)
  {
    purrgo_log("GNSS #%lu: on after %lu s off (GNSS_PWR=%d GNSS_EN=%d)", (unsigned long)s_window,
               (unsigned long)(pause_ms / 1000U), (int)HAL_GPIO_ReadPin(GNSS_PWR_GPIO_Port, GNSS_PWR_Pin),
               (int)HAL_GPIO_ReadPin(GNSS_EN_GPIO_Port, GNSS_EN_Pin));
  }
  else
  {
    log_pins("on, first window");
  }
#if PURRGO_STAGE7_GNSS_DUTY
  s_window_open = true;
#else
  s_next_ms = HAL_GetTick() + (uint32_t)PURRGO_STAGE4_GNSS_ON_S * 1000U;
#endif
}

static void end_window(const char *reason)
{
#if PURRGO_STAGE4_GNSS_RX
  /* Сначала приём выключается (PA2/PA3 в Analog), потом снимается питание. */
  purrgo_gnss_probe_poll();
  purrgo_gnss_probe_stop();
  report_window(reason);
#else
  (void)reason;
#endif
#if PURRGO_STAGE7_GNSS_DUTY
  s_pvt_base += purrgo_gnss_probe_result()->pvt;
  s_window_open = false;
#endif
  purrgo_gnss_power_off();
  s_off_at_ms = HAL_GetTick();
  log_pins("off");
#if PURRGO_STAGE7_GNSS_DUTY
  /* Паузу назначает автомат. */
#elif PURRGO_STAGE4_GNSS_OFF_S != 0
  s_next_ms = s_off_at_ms + (uint32_t)PURRGO_STAGE4_GNSS_OFF_S * 1000U;
#else
  s_active = false;   /* одно окно */
#endif
}

#if PURRGO_STAGE7_GNSS_DUTY
/* Решение приёмника для автомата из результата пробы (NAV-PVT последнего кадра окна). */
static purrgo_gnss_duty_input_t duty_input(void)
{
  purrgo_gnss_duty_input_t in;

  memset(&in, 0, sizeof in);
  in.fix_seq = s_pvt_base;
  if (!s_window_open)
  {
    return in;
  }

  const purrgo_gnss_probe_t *r = purrgo_gnss_probe_result();
  const uint8_t date_time = UBX_PVT_VALID_DATE | UBX_PVT_VALID_TIME;

  in.fix_seq += r->pvt;
  in.bbr_lost = (r->cfg_mode == PURRGO_CFG_RESENT);
  if (r->pvt != 0U)
  {
    in.valid = ((r->pvt_flags & UBX_PVT_FLAG_FIXOK) != 0U);
    in.time_valid = ((r->pvt_valid & date_time) == date_time);
    in.fix_type = r->pvt_fix;
    in.acc_valid = true;
    in.hacc_mm = r->hacc_last_mm;
  }
  return in;
}

static void duty_op_on(void *ctx)
{
  (void)ctx;
  start_window();
}

static void duty_op_off(void *ctx)
{
  (void)ctx;
  end_window(s_duty.why);
}

#if PURRGO_STAGE7_GNSS_CONT
/* Приёмник остаётся включённым: ключи PSM уходят из poll() по одному (не блокирует). */
static void duty_op_cont(void *ctx)
{
  (void)ctx;
  purrgo_gnss_probe_enter_psm();
}
#endif

/* Решения автомата в лог. Строки идут после отчёта окна (report_window) и строки GNSS #n: off. */
static void duty_log_events(void)
{
  const uint32_t ev = purrgo_gnss_duty_take_events(&s_duty);
  const unsigned long n = (unsigned long)s_window;

  if ((ev & PURRGO_GNSS_DUTY_EV_ON) != 0U)
  {
    purrgo_log("DUTY #%lu: window %s%s%s%s, timeout %lu s, misses in a row %u", n, s_duty.long_timeout ? "COLD" : "HOT",
               (s_duty.cold_why != NULL) ? " (" : "", (s_duty.cold_why != NULL) ? s_duty.cold_why : "",
               (s_duty.cold_why != NULL) ? ")" : "", (unsigned long)(purrgo_gnss_duty_search_limit_ms(&s_duty) / 1000U),
               (unsigned)s_duty.misses);
  }
  if ((ev & PURRGO_GNSS_DUTY_EV_COLD) != 0U)
  {
    purrgo_log("DUTY #%lu: window became COLD (%s), timeout %lu s", n, s_duty.cold_why,
               (unsigned long)(purrgo_gnss_duty_search_limit_ms(&s_duty) / 1000U));
  }
  if ((ev & PURRGO_GNSS_DUTY_EV_ACCEPT) != 0U)
  {
    purrgo_log("DUTY #%lu: ACCEPT (%s), first fix %lu ms, window %lu ms, hAcc %ld mm", n, s_duty.why,
               (unsigned long)s_duty.last_ttf_ms, (unsigned long)s_duty.last_on_ms,
               (s_duty.last_hacc_mm == 0xFFFFFFFFU) ? -1L : (long)s_duty.last_hacc_mm);
    if (s_duty.state != PURRGO_GNSS_DUTY_CONT)
    {
      purrgo_log("DUTY #%lu: pause %lu s, heavy windows in a row %u (continuous at %u, heavy above %u %% of %lu s)", n,
                 (unsigned long)(s_duty.last_pause_ms / 1000U), (unsigned)s_duty.heavy_run,
                 (unsigned)s_duty.cfg.heavy_count, (unsigned)s_duty.cfg.heavy_pct,
                 (unsigned long)(s_duty.cfg.period_ms / 1000U));
    }
  }
  if ((ev & PURRGO_GNSS_DUTY_EV_MISS) != 0U)
  {
    purrgo_log("DUTY #%lu: MISS (%s), %u in a row, pause %lu s", n, s_duty.why, (unsigned)s_duty.misses,
               (unsigned long)(s_duty.last_pause_ms / 1000U));
  }
  if ((ev & PURRGO_GNSS_DUTY_EV_CONT) != 0U)
  {
    purrgo_log("DUTY #%lu: continuous mode (%u heavy windows in a row, each above %u %% of the %lu s period)", n,
               (unsigned)s_duty.cfg.heavy_count, (unsigned)s_duty.cfg.heavy_pct,
               (unsigned long)(s_duty.cfg.period_ms / 1000U));
  }
  if ((ev & PURRGO_GNSS_DUTY_EV_RETRY) != 0U)
  {
    purrgo_log("DUTY #%lu: continuous mode ended by time, trying the cycle again", n);
  }
}
#endif

void purrgo_gnss_cycle_init(void)
{
  s_active = true;
#if PURRGO_STAGE7_GNSS_DUTY
#if PURRGO_STAGE7_GNSS_CONT
  static const purrgo_gnss_duty_ops_t ops = { duty_op_on, duty_op_off, duty_op_cont };
#else
  static const purrgo_gnss_duty_ops_t ops = { duty_op_on, duty_op_off, NULL };
#endif
  purrgo_gnss_duty_cfg_t cfg;

  purrgo_gnss_duty_cfg_default(&cfg);
#if !PURRGO_STAGE7_GNSS_CONT
  cfg.heavy_count = 0U;   /* без PURRGO_STAGE7_GNSS_CONT непрерывного режима нет (как в 7.8a) */
#endif
  purrgo_gnss_duty_init(&s_duty, &cfg, &ops, NULL);
  s_duty_pending = true;
#else
  s_next_ms = HAL_GetTick();
#endif
}

#if PURRGO_STAGE7_GNSS_DUTY
void purrgo_gnss_cycle_poll(void)
{
  if (!s_active)
  {
    return;
  }
  if (s_duty_pending)
  {
    /* Первое окно: фикса ещё не было, старт холодный. Включение блокирующее (purrgo_gnss_duty_start -> power_on). */
    const purrgo_gnss_duty_input_t in = duty_input();

    s_duty_pending = false;
    purrgo_gnss_duty_start(&s_duty, HAL_GetTick(), &in, false);
    duty_log_events();
    return;
  }
  if (s_window_open)
  {
    purrgo_gnss_probe_poll();
  }
  {
    const purrgo_gnss_duty_input_t in = duty_input();

    purrgo_gnss_duty_tick(&s_duty, HAL_GetTick(), &in);
  }
  duty_log_events();
}
#else
void purrgo_gnss_cycle_poll(void)
{
  if (!s_active)
  {
    return;
  }

#if PURRGO_STAGE4_GNSS_RX
  if (purrgo_gnss_power_is_on())
  {
    purrgo_gnss_probe_poll();
    if ((PURRGO_STAGE4_GNSS_HOLD_S != 0) && purrgo_gnss_probe_has_fix())
    {
      const uint32_t hold_end = s_t0_ms + purrgo_gnss_probe_result()->t_fix_ms + (uint32_t)PURRGO_STAGE4_GNSS_HOLD_S * 1000U;

      if ((int32_t)(HAL_GetTick() - hold_end) >= 0)
      {
        end_window("fix+hold");
        return;
      }
    }
  }
#endif

  if ((int32_t)(HAL_GetTick() - s_next_ms) < 0)
  {
    return;
  }

  if (!purrgo_gnss_power_is_on())
  {
    start_window();
  }
  else
  {
    end_window("window end");
  }
}
#endif /* PURRGO_STAGE7_GNSS_DUTY */

bool purrgo_gnss_cycle_rx_active(void)
{
#if PURRGO_STAGE4_GNSS_RX
  return s_active && purrgo_gnss_power_is_on();
#else
  return false;
#endif
}

#if PURRGO_STAGE7_GNSS_STOP
bool purrgo_gnss_cycle_stop_arm(void)
{
  return purrgo_gnss_cycle_rx_active() && purrgo_gnss_probe_stop_arm();
}

void purrgo_gnss_cycle_stop_disarm(void)
{
  purrgo_gnss_probe_stop_disarm();
}
#else
bool purrgo_gnss_cycle_stop_arm(void)
{
  return false;
}

void purrgo_gnss_cycle_stop_disarm(void)
{
}
#endif

uint32_t purrgo_gnss_cycle_next_ms(void)
{
  if (!s_active)
  {
    return PURRGO_GNSS_CYCLE_NO_EVENT;
  }
#if PURRGO_STAGE7_GNSS_DUTY
  /* Срок задаёт автомат: конец ожидания фикса или выдержки, начало следующего окна. */
  if (s_duty_pending)
  {
    return 1U;
  }
  uint32_t ms = purrgo_gnss_duty_wait_ms(&s_duty, HAL_GetTick());

  if (ms == UINT32_MAX)
  {
    return PURRGO_GNSS_CYCLE_NO_EVENT;   /* автомат остановлен */
  }
  if (ms < 1U)
  {
    ms = 1U;
  }
#else
  const int32_t rem = (int32_t)(s_next_ms - HAL_GetTick());
  uint32_t ms = (rem < 1) ? 1U : (uint32_t)rem;
#endif

#if PURRGO_STAGE4_GNSS_RX
#if PURRGO_STAGE7_GNSS_STOP
  /* Шаг 7.3: во сне в окне будит будильник (и буфер LPDMA1 как запас); пока Stop 2 не разрешён - короткий сон в Sleep. */
  if (purrgo_gnss_power_is_on())
  {
    const uint32_t cap = purrgo_gnss_probe_stop_ready(HAL_GetTick()) ? (uint32_t)PURRGO_STAGE7_STOP_WAKE_MS
                                                                     : (uint32_t)PURRGO_STAGE7_STOP_QUIET_MS;
    if (ms > cap)
    {
      ms = cap;
    }
  }
#elif PURRGO_STAGE7_GNSS_DMA
  /* Приём по DMA не будит МК на каждый байт: буфер 2048 байт забираем не реже чем раз в 250 мс (gnss_probe.h). */
  if (purrgo_gnss_power_is_on() && (ms > 250U))
  {
    ms = 250U;
  }
#else
  if (purrgo_gnss_power_is_on() && (ms > 1000U))
  {
    ms = 1000U;   /* в окне проверять срок «фикс + выдержка» не реже раза в секунду */
  }
#endif
#endif
  return ms;
}

#endif /* PURRGO_STAGE4_GNSS_ON_S != 0 */
