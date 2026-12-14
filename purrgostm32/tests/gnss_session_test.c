/*
 * Хост-тест App/Src/drv/gnss_session.c (шаг 9.1.12), из каталога purrgostm32:
 *   gcc -std=c11 -Wall -Wextra -fsanitize=address,undefined -IApp/Inc/drv tests/gnss_session_test.c \
 *       App/Src/drv/gnss_session.c -o /tmp/gnss_session_test && /tmp/gnss_session_test
 */
#include "gnss_session.h"

#include <stdio.h>

static int s_fail;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); s_fail++; } } while (0)

static void feed(purrgo_gnss_session_t *s, uint32_t now, const char *text)
{
  while (*text != '\0')
  {
    purrgo_gnss_session_byte(s, now, (uint8_t)*text++);
  }
}

int main(void)
{
  purrgo_gnss_session_t s = {0};

  CHECK(purrgo_gnss_session_wait_ms(&s, 0U) == UINT32_MAX);
  CHECK(!purrgo_gnss_session_poll(&s, 100000U, 0U, 0U, false));

  /* Модуль заговорил: отправка после паузы. */
  purrgo_gnss_session_start(&s, 1000U, false);
  feed(&s, 1200U, "xx$GNRMC");
  CHECK(!purrgo_gnss_session_poll(&s, 1499U, 0U, 0U, false));
  CHECK(purrgo_gnss_session_poll(&s, 1500U, 0U, 0U, false));
  purrgo_gnss_session_sent(&s, 1600U);
  /* Все ответы пришли: больше ничего. */
  CHECK(!purrgo_gnss_session_poll(&s, 1700U, 5U, 5U, false));
  CHECK(s.state == PURRGO_GNSS_SESSION_DONE);
  CHECK(purrgo_gnss_session_wait_ms(&s, 1700U) == UINT32_MAX);

  /* Модуль молчит: по таймауту, три попытки и стоп. */
  uint32_t now = 10000U;

  purrgo_gnss_session_start(&s, now, false);
  CHECK(!purrgo_gnss_session_poll(&s, now + 1499U, 0U, 0U, false));
  now += 1500U;
  for (unsigned i = 0U; i < PURRGO_GNSS_SESSION_MAX_TRIES; i++)
  {
    CHECK(purrgo_gnss_session_poll(&s, now, 0U, 5U, false));
    purrgo_gnss_session_sent(&s, now);
    now += PURRGO_GNSS_SESSION_ACK_MS;
  }
  CHECK(!purrgo_gnss_session_poll(&s, now, 0U, 5U, false));
  CHECK(s.state == PURRGO_GNSS_SESSION_DONE);

  /* Часть ответов есть: повтора нет. Начало кадра UBX тоже "модуль заговорил". */
  purrgo_gnss_session_start(&s, 0U, false);
  CHECK(!s.heard);   /* шаг 9.1.19: heard - модуль прислал \"$G\" или B5 62 */
  purrgo_gnss_session_byte(&s, 10U, 0xB5U);
  CHECK(!s.heard);
  purrgo_gnss_session_byte(&s, 10U, 0x62U);
  CHECK(s.state == PURRGO_GNSS_SESSION_SETTLE);
  CHECK(s.heard);
  purrgo_gnss_session_sent(&s, 400U);
  CHECK(!purrgo_gnss_session_poll(&s, 400U + PURRGO_GNSS_SESSION_ACK_MS, 2U, 5U, false));
  CHECK(s.state == PURRGO_GNSS_SESSION_DONE);

  /* Профиль трекера: первый раз отправка, все ACK без NAK - дальше KEPT по NAV-PVT. */
  static const uint8_t pvt[] = {0xB5U, 0x62U, 0x01U, 0x07U};

  purrgo_gnss_session_start(&s, 0U, true);
  CHECK(s.mode == PURRGO_GNSS_CFG_SENT);
  purrgo_gnss_session_sent(&s, 100U);
  CHECK(!purrgo_gnss_session_poll(&s, 200U, 5U, 5U, false));
  CHECK(s.bbr_known);
  purrgo_gnss_session_start(&s, 1000U, true);
  CHECK(s.mode == PURRGO_GNSS_CFG_KEPT);
  for (unsigned i = 0U; i < sizeof pvt; i++)
  {
    purrgo_gnss_session_byte(&s, 1100U, pvt[i]);
  }
  CHECK((s.state == PURRGO_GNSS_SESSION_DONE) && (s.mode == PURRGO_GNSS_CFG_KEPT));

  /* Пошёл NMEA: BBR потерян. */
  purrgo_gnss_session_start(&s, 2000U, true);
  feed(&s, 2100U, "$GN");
  CHECK((s.mode == PURRGO_GNSS_CFG_RESENT) && !s.bbr_known);
  CHECK(purrgo_gnss_session_poll(&s, 2400U, 0U, 0U, false));

  /* Тишина - тоже потерян; NAK не даёт считать BBR записанным. */
  s.bbr_known = true;
  purrgo_gnss_session_start(&s, 5000U, true);
  CHECK(purrgo_gnss_session_poll(&s, 5000U + PURRGO_GNSS_SESSION_KEPT_MS, 0U, 0U, false));
  CHECK(s.mode == PURRGO_GNSS_CFG_RESENT);
  purrgo_gnss_session_sent(&s, 9000U);
  CHECK(!purrgo_gnss_session_poll(&s, 9100U, 5U, 5U, true));
  CHECK(!s.bbr_known);

  /* Навигация BBR не использует. */
  s.bbr_known = true;
  purrgo_gnss_session_start(&s, 10000U, false);
  CHECK(s.state == PURRGO_GNSS_SESSION_WAIT_RX);

  printf(s_fail ? "%d FAILED\n" : "all passed\n", s_fail);
  return s_fail != 0;
}
