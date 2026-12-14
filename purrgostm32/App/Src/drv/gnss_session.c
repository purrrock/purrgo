/*
 * Шаг 9.1.12: когда слать настройку приёмнику. См. gnss_session.h.
 */
#include "gnss_session.h"

static void enter(purrgo_gnss_session_t *s, purrgo_gnss_session_state_t state, uint32_t now_ms)
{
  s->state = state;
  s->t = now_ms;
}

/* Сколько мс прошло (0, если метка в будущем). */
static uint32_t since(uint32_t now_ms, uint32_t t)
{
  const int32_t diff = (int32_t)(now_ms - t);

  return (diff > 0) ? (uint32_t)diff : 0U;
}

/* Срок текущего состояния, мс; 0 - срока нет. */
static uint32_t limit_ms(const purrgo_gnss_session_t *s)
{
  switch (s->state)
  {
    case PURRGO_GNSS_SESSION_WAIT_RX:  return PURRGO_GNSS_SESSION_SILENT_MS;
    case PURRGO_GNSS_SESSION_SETTLE:   return PURRGO_GNSS_SESSION_SETTLE_MS;
    case PURRGO_GNSS_SESSION_WAIT_ACK: return PURRGO_GNSS_SESSION_ACK_MS;
    case PURRGO_GNSS_SESSION_WAIT_KEPT: return PURRGO_GNSS_SESSION_KEPT_MS;
    default:                           return 0U;
  }
}

void purrgo_gnss_session_start(purrgo_gnss_session_t *s, uint32_t now_ms, bool persist)
{
  s->tries = 0U;
  s->history = 0U;
  s->heard = false;
  s->persist = persist;
  s->mode = PURRGO_GNSS_CFG_SENT;
  if (persist && s->bbr_known)
  {
    s->mode = PURRGO_GNSS_CFG_KEPT;
    enter(s, PURRGO_GNSS_SESSION_WAIT_KEPT, now_ms);
  }
  else
  {
    enter(s, PURRGO_GNSS_SESSION_WAIT_RX, now_ms);
  }
}

/* BBR не подтвердился: забыть о нём и отправить настройку. */
static void bbr_lost(purrgo_gnss_session_t *s)
{
  s->bbr_known = false;
  s->mode = PURRGO_GNSS_CFG_RESENT;
}

void purrgo_gnss_session_byte(purrgo_gnss_session_t *s, uint32_t now_ms, uint8_t byte)
{
  s->history = (s->history << 8) | byte;

  const bool nmea = ((s->history & 0xFFFFU) == 0x2447U);           /* "$G" */
  const bool ubx = ((s->history & 0xFFFFU) == 0xB562U);
  const bool pvt = (s->history == 0xB5620107U);

  if (nmea || ubx)
  {
    s->heard = true;
  }
  if (s->state == PURRGO_GNSS_SESSION_WAIT_KEPT)
  {
    if (pvt)
    {
      s->state = PURRGO_GNSS_SESSION_DONE;
    }
    else if (nmea)
    {
      bbr_lost(s);
      enter(s, PURRGO_GNSS_SESSION_SETTLE, now_ms);
    }
  }
  else if ((s->state == PURRGO_GNSS_SESSION_WAIT_RX) && (nmea || ubx))
  {
    enter(s, PURRGO_GNSS_SESSION_SETTLE, now_ms);
  }
}

bool purrgo_gnss_session_poll(purrgo_gnss_session_t *s, uint32_t now_ms, uint8_t replies, uint8_t count, bool nak)
{
  const uint32_t limit = limit_ms(s);

  if (s->state == PURRGO_GNSS_SESSION_WAIT_ACK)
  {
    if ((count != 0U) && (replies >= count))
    {
      s->state = PURRGO_GNSS_SESSION_DONE;
      if (s->persist)
      {
        s->bbr_known = !nak;
      }
      return false;
    }
    if (since(now_ms, s->t) < limit)
    {
      return false;
    }
    if ((replies == 0U) && (s->tries < PURRGO_GNSS_SESSION_MAX_TRIES))
    {
      return true;
    }
    s->state = PURRGO_GNSS_SESSION_DONE;   /* часть ответов потерялась или модуль не отвечает */
    return false;
  }
  if ((limit == 0U) || (since(now_ms, s->t) < limit))
  {
    return false;
  }
  if (s->state == PURRGO_GNSS_SESSION_WAIT_KEPT)
  {
    bbr_lost(s);
  }
  return true;
}

void purrgo_gnss_session_sent(purrgo_gnss_session_t *s, uint32_t now_ms)
{
  s->tries++;
  enter(s, PURRGO_GNSS_SESSION_WAIT_ACK, now_ms);
}

uint32_t purrgo_gnss_session_wait_ms(const purrgo_gnss_session_t *s, uint32_t now_ms)
{
  const uint32_t limit = limit_ms(s);

  if (limit == 0U)
  {
    return UINT32_MAX;
  }
  const uint32_t spent = since(now_ms, s->t);

  return (limit > spent) ? (limit - spent) : 0U;
}
