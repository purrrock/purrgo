/*
 * Шаг 9.1.19: контроль связи с GNSS-модулем. См. gnss_link.h.
 */
#include "gnss_link.h"

/* Сколько мс прошло (0, если метка в будущем). */
static uint32_t since(uint32_t now_ms, uint32_t t)
{
  const int32_t diff = (int32_t)(now_ms - t);

  return (diff > 0) ? (uint32_t)diff : 0U;
}

void purrgo_gnss_link_start(purrgo_gnss_link_t *l, uint32_t now_ms)
{
  l->t_start = now_ms;
  l->t_bytes = now_ms;
  l->bytes_seen = 0U;
  l->alive = false;
  l->reported = false;
}

purrgo_gnss_link_event_t purrgo_gnss_link_poll(purrgo_gnss_link_t *l, uint32_t now_ms, uint32_t bytes, bool heard)
{
  const bool moved = (bytes != l->bytes_seen);

  if (moved)
  {
    l->bytes_seen = bytes;
    l->t_bytes = now_ms;
  }

  /* Раз заговорив, модуль "живой" до конца включения: heard в сессии сбрасывается при смене профиля, это не отказ. */
  if (heard || l->alive)
  {
    if (!l->alive || (l->reported && moved))
    {
      l->alive = true;
      l->reported = false;
      return PURRGO_GNSS_LINK_ALIVE;
    }
    if (!l->reported && (since(now_ms, l->t_bytes) >= PURRGO_GNSS_LINK_STOPPED_MS))
    {
      l->reported = true;
      return PURRGO_GNSS_LINK_STOPPED;
    }
    return PURRGO_GNSS_LINK_NONE;
  }

  if (l->reported)
  {
    return PURRGO_GNSS_LINK_NONE;
  }
  if ((bytes == 0U) && (since(now_ms, l->t_start) >= PURRGO_GNSS_LINK_NO_DATA_MS))
  {
    l->reported = true;
    return PURRGO_GNSS_LINK_NO_DATA;
  }
  if ((bytes != 0U) && (since(now_ms, l->t_start) >= PURRGO_GNSS_LINK_NOT_VALID_MS))
  {
    l->reported = true;
    return PURRGO_GNSS_LINK_NOT_VALID;
  }
  return PURRGO_GNSS_LINK_NONE;
}
