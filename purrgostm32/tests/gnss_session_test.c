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
  CHECK(!purrgo_gnss_session_poll(&s, 100000U, 0U, 0U));

  /* Модуль заговорил: отправка после паузы. */
  purrgo_gnss_session_start(&s, 1000U);
  feed(&s, 1200U, "xx$GNRMC");
  CHECK(!purrgo_gnss_session_poll(&s, 1499U, 0U, 0U));
  CHECK(purrgo_gnss_session_poll(&s, 1500U, 0U, 0U));
  purrgo_gnss_session_sent(&s, 1600U);
  /* Все ответы пришли: больше ничего. */
  CHECK(!purrgo_gnss_session_poll(&s, 1700U, 5U, 5U));
  CHECK(s.state == PURRGO_GNSS_SESSION_DONE);
  CHECK(purrgo_gnss_session_wait_ms(&s, 1700U) == UINT32_MAX);

  /* Модуль молчит: по таймауту, три попытки и стоп. */
  uint32_t now = 10000U;

  purrgo_gnss_session_start(&s, now);
  CHECK(!purrgo_gnss_session_poll(&s, now + 1499U, 0U, 0U));
  now += 1500U;
  for (unsigned i = 0U; i < PURRGO_GNSS_SESSION_MAX_TRIES; i++)
  {
    CHECK(purrgo_gnss_session_poll(&s, now, 0U, 5U));
    purrgo_gnss_session_sent(&s, now);
    now += PURRGO_GNSS_SESSION_ACK_MS;
  }
  CHECK(!purrgo_gnss_session_poll(&s, now, 0U, 5U));
  CHECK(s.state == PURRGO_GNSS_SESSION_DONE);

  /* Часть ответов есть: повтора нет. Начало кадра UBX тоже "модуль заговорил". */
  purrgo_gnss_session_start(&s, 0U);
  purrgo_gnss_session_byte(&s, 10U, 0xB5U);
  purrgo_gnss_session_byte(&s, 10U, 0x62U);
  CHECK(s.state == PURRGO_GNSS_SESSION_SETTLE);
  purrgo_gnss_session_sent(&s, 400U);
  CHECK(!purrgo_gnss_session_poll(&s, 400U + PURRGO_GNSS_SESSION_ACK_MS, 2U, 5U));
  CHECK(s.state == PURRGO_GNSS_SESSION_DONE);

  printf(s_fail ? "%d FAILED\n" : "all passed\n", s_fail);
  return s_fail != 0;
}
