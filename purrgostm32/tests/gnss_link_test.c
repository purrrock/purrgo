/*
 * Хост-тест App/Src/drv/gnss_link.c (шаг 9.1.19), из каталога purrgostm32:
 *   gcc -std=c11 -Wall -Wextra -fsanitize=address,undefined -IApp/Inc/drv tests/gnss_link_test.c \
 *       App/Src/drv/gnss_link.c -o /tmp/gnss_link_test && /tmp/gnss_link_test
 */
#include "gnss_link.h"

#include <stdio.h>

static int s_fail;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); s_fail++; } } while (0)

int main(void)
{
  purrgo_gnss_link_t l;

  /* Модуль заговорил сразу: одно ALIVE, дальше тишина. */
  purrgo_gnss_link_start(&l, 1000U);
  CHECK(purrgo_gnss_link_poll(&l, 1100U, 0U, false) == PURRGO_GNSS_LINK_NONE);
  CHECK(purrgo_gnss_link_poll(&l, 1500U, 200U, true) == PURRGO_GNSS_LINK_ALIVE);
  CHECK(purrgo_gnss_link_poll(&l, 1600U, 400U, true) == PURRGO_GNSS_LINK_NONE);

  /* Линии оборваны: ни байта. NO_DATA ровно один раз и ровно по сроку. */
  purrgo_gnss_link_start(&l, 5000U);
  CHECK(purrgo_gnss_link_poll(&l, 5000U + PURRGO_GNSS_LINK_NO_DATA_MS - 1U, 0U, false) == PURRGO_GNSS_LINK_NONE);
  CHECK(purrgo_gnss_link_poll(&l, 5000U + PURRGO_GNSS_LINK_NO_DATA_MS, 0U, false) == PURRGO_GNSS_LINK_NO_DATA);
  CHECK(purrgo_gnss_link_poll(&l, 5000U + 5U * PURRGO_GNSS_LINK_NO_DATA_MS, 0U, false) == PURRGO_GNSS_LINK_NONE);
  /* Модуль ожил позже: ALIVE закрывает эпизод. */
  CHECK(purrgo_gnss_link_poll(&l, 90000U, 50U, true) == PURRGO_GNSS_LINK_ALIVE);

  /* Байты есть, протокола нет (не тот baud). */
  purrgo_gnss_link_start(&l, 0U);
  CHECK(purrgo_gnss_link_poll(&l, 1000U, 30U, false) == PURRGO_GNSS_LINK_NONE);
  CHECK(purrgo_gnss_link_poll(&l, PURRGO_GNSS_LINK_NO_DATA_MS + 1U, 90U, false) == PURRGO_GNSS_LINK_NONE);
  CHECK(purrgo_gnss_link_poll(&l, PURRGO_GNSS_LINK_NOT_VALID_MS, 400U, false) == PURRGO_GNSS_LINK_NOT_VALID);
  CHECK(purrgo_gnss_link_poll(&l, PURRGO_GNSS_LINK_NOT_VALID_MS + 1000U, 500U, false) == PURRGO_GNSS_LINK_NONE);

  /* Говорил и замолчал: STOPPED по сроку от последнего байта; поток возобновился - ALIVE. */
  purrgo_gnss_link_start(&l, 0U);
  CHECK(purrgo_gnss_link_poll(&l, 1000U, 100U, true) == PURRGO_GNSS_LINK_ALIVE);
  CHECK(purrgo_gnss_link_poll(&l, 2000U, 200U, true) == PURRGO_GNSS_LINK_NONE);
  CHECK(purrgo_gnss_link_poll(&l, 2000U + PURRGO_GNSS_LINK_STOPPED_MS - 1U, 200U, true) == PURRGO_GNSS_LINK_NONE);
  CHECK(purrgo_gnss_link_poll(&l, 2000U + PURRGO_GNSS_LINK_STOPPED_MS, 200U, true) == PURRGO_GNSS_LINK_STOPPED);
  CHECK(purrgo_gnss_link_poll(&l, 2000U + 2U * PURRGO_GNSS_LINK_STOPPED_MS, 200U, true) == PURRGO_GNSS_LINK_NONE);
  CHECK(purrgo_gnss_link_poll(&l, 100000U, 230U, true) == PURRGO_GNSS_LINK_ALIVE);
  CHECK(purrgo_gnss_link_poll(&l, 100100U, 260U, true) == PURRGO_GNSS_LINK_NONE);

  /* Сессия сбросила heard (смена профиля) при идущем потоке: не отказ. */
  purrgo_gnss_link_start(&l, 0U);
  CHECK(purrgo_gnss_link_poll(&l, 1000U, 100U, true) == PURRGO_GNSS_LINK_ALIVE);
  CHECK(purrgo_gnss_link_poll(&l, 40000U, 900U, false) == PURRGO_GNSS_LINK_NONE);
  CHECK(purrgo_gnss_link_poll(&l, 41000U, 1000U, false) == PURRGO_GNSS_LINK_NONE);

  /* Повторное включение (окно трекера) начинает отсчёт заново и снова может сообщить. */
  purrgo_gnss_link_start(&l, 200000U);
  CHECK(purrgo_gnss_link_poll(&l, 200000U + PURRGO_GNSS_LINK_NO_DATA_MS, 0U, false) == PURRGO_GNSS_LINK_NO_DATA);

  /* Переход счётчика времени через 2^32. */
  purrgo_gnss_link_start(&l, 0xFFFFFF00U);
  CHECK(purrgo_gnss_link_poll(&l, 0xFFFFFF00U + 5000U, 0U, false) == PURRGO_GNSS_LINK_NONE);
  CHECK(purrgo_gnss_link_poll(&l, 0xFFFFFF00U + PURRGO_GNSS_LINK_NO_DATA_MS, 0U, false) == PURRGO_GNSS_LINK_NO_DATA);

  printf(s_fail == 0 ? "gnss_link_test: OK\n" : "gnss_link_test: %d FAILED\n", s_fail);
  return s_fail != 0;
}
