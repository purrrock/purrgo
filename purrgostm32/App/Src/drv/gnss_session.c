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
    default:                           return 0U;
  }
}

void purrgo_gnss_session_start(purrgo_gnss_session_t *s, uint32_t now_ms)
{
  s->tries = 0U;
  s->prev = 0U;
  enter(s, PURRGO_GNSS_SESSION_WAIT_RX, now_ms);
}

void purrgo_gnss_session_byte(purrgo_gnss_session_t *s, uint32_t now_ms, uint8_t byte)
{
  const bool speaks = ((s->prev == '$') && (byte == 'G')) || ((s->prev == 0xB5U) && (byte == 0x62U));

  s->prev = byte;
  if (speaks && (s->state == PURRGO_GNSS_SESSION_WAIT_RX))
  {
    enter(s, PURRGO_GNSS_SESSION_SETTLE, now_ms);
  }
}

bool purrgo_gnss_session_poll(purrgo_gnss_session_t *s, uint32_t now_ms, uint8_t replies, uint8_t count)
{
  const uint32_t limit = limit_ms(s);

  if (s->state == PURRGO_GNSS_SESSION_WAIT_ACK)
  {
    if ((count != 0U) && (replies >= count))
    {
      s->state = PURRGO_GNSS_SESSION_DONE;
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
  return (limit != 0U) && (since(now_ms, s->t) >= limit);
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
