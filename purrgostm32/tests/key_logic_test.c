/*
 * Хост-тест App/Src/drv/key_logic.c (шаг 9.1.9). Из каталога purrgostm32:
 *   gcc -std=gnu11 -Wall -Wextra -fsanitize=address,undefined -I ../include -I App/Inc/drv tests/key_logic_test.c \
 *       App/Src/drv/key_logic.c -o /tmp/key_logic_test && /tmp/key_logic_test
 */
#include "key_logic.h"

#include <stdio.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static key_logic_t k;

static purrgo_btn_t take(void)
{
  purrgo_btn_t e = (purrgo_btn_t)-1;
  return key_logic_get_event(&k, &e) ? e : (purrgo_btn_t)-1;
}
static bool empty(void)
{
  purrgo_btn_t e;
  return !key_logic_get_event(&k, &e);
}

int main(void)
{
  /* Короткое нажатие. */
  key_logic_init(&k, 0, 1000);
  key_logic_sample(&k, 0x1, 1100, false);
  key_logic_advance(&k, 1130, false);
  CHECK(empty());
  key_logic_sample(&k, 0x0, 1250, false);
  CHECK(empty());
  key_logic_advance(&k, 1270, false);
  CHECK(take() == PURRGO_BTN_KEY1_SHORT);
  CHECK(empty());
  CHECK(key_logic_next_ms(&k, 1270, false) == KEY_LOGIC_NEVER);

  /* Дребезг при нажатии и отпускании: одно событие. */
  key_logic_sample(&k, 0x2, 2000, false);
  key_logic_sample(&k, 0x0, 2003, false);
  key_logic_sample(&k, 0x2, 2006, false);
  key_logic_sample(&k, 0x0, 2009, false);
  key_logic_sample(&k, 0x2, 2012, false);
  key_logic_advance(&k, 2040, false);
  key_logic_sample(&k, 0x0, 2200, false);
  key_logic_sample(&k, 0x2, 2204, false);
  key_logic_sample(&k, 0x0, 2208, false);
  key_logic_advance(&k, 2300, false);
  CHECK(take() == PURRGO_BTN_KEY2_SHORT);
  CHECK(empty());

  /* Дрожание короче debounce: ничего. */
  key_logic_sample(&k, 0x4, 3000, false);
  key_logic_sample(&k, 0x0, 3010, false);
  key_logic_advance(&k, 3100, false);
  CHECK(empty());

  /* LONG один раз, при отпускании SHORT нет. Срок: 500 мс от стабильного нажатия (t+20). */
  key_logic_sample(&k, 0x4, 4000, false);
  CHECK(key_logic_next_ms(&k, 4000, false) == 20);
  key_logic_advance(&k, 4020, false);
  CHECK(key_logic_next_ms(&k, 4020, false) == 500);
  key_logic_advance(&k, 4519, false);
  CHECK(empty());
  key_logic_advance(&k, 4520, false);
  CHECK(take() == PURRGO_BTN_KEY3_LONG);
  CHECK(key_logic_next_ms(&k, 4520, false) == KEY_LOGIC_NEVER);   /* держится после LONG: спим до отпускания */
  key_logic_advance(&k, 9000, false);
  CHECK(empty());
  key_logic_sample(&k, 0x0, 9100, false);
  key_logic_advance(&k, 9200, false);
  CHECK(empty());

  /* Главное: цикл был занят (кадр карты), нажатие и отпускание пришли как два фронта, разобраны потом. */
  key_logic_sample(&k, 0x8, 10000, false);
  key_logic_sample(&k, 0x0, 10150, false);
  key_logic_advance(&k, 12500, false);
  CHECK(take() == PURRGO_BTN_KEY4_SHORT);
  CHECK(empty());

  /* То же для долгого: LONG по времени удержания, а не по моменту разбора. */
  key_logic_sample(&k, 0x1, 20000, false);
  key_logic_sample(&k, 0x0, 20800, false);
  key_logic_advance(&k, 23000, false);
  CHECK(take() == PURRGO_BTN_KEY1_LONG);
  CHECK(empty());

  /* Отпущено за 510 мс, пока ждал debounce LONG: это SHORT, не LONG. */
  key_logic_sample(&k, 0x2, 30000, false);
  key_logic_sample(&k, 0x0, 30515, false);   /* стабильное нажатие с 30020, 495 мс */
  key_logic_advance(&k, 30600, false);
  CHECK(take() == PURRGO_BTN_KEY2_SHORT);
  CHECK(empty());

  /* Комбинация K1+K4 только при разрешении, через 1000 мс от последней нажатой. */
  key_logic_sample(&k, 0x1, 40000, true);
  key_logic_sample(&k, 0x9, 40100, true);
  key_logic_advance(&k, 40700, true);
  CHECK(take() == PURRGO_BTN_KEY1_LONG);   /* LONG каждой кнопки раньше комбинации, как в старом драйвере (FSM их в режиме трекера игнорирует) */
  CHECK(take() == PURRGO_BTN_KEY4_LONG);
  CHECK(empty());
  key_logic_advance(&k, 41119, true);
  CHECK(empty());
  key_logic_advance(&k, 41120, true);
  CHECK(take() == PURRGO_BTN_COMBO_K1_K4);
  CHECK(empty());
  key_logic_sample(&k, 0x0, 41500, true);
  key_logic_advance(&k, 41600, true);
  CHECK(empty());   /* после комбинации SHORT нет */

  /* Без разрешения комбинации нет. */
  key_logic_sample(&k, 0x9, 50000, false);
  key_logic_advance(&k, 53000, false);
  CHECK(take() == PURRGO_BTN_KEY1_LONG);
  CHECK(take() == PURRGO_BTN_KEY4_LONG);
  CHECK(empty());
  key_logic_sample(&k, 0x0, 53100, false);
  key_logic_advance(&k, 53200, false);

  /* Кнопка удержана со старта: событий нет, пока не отпустили; отпускание SHORT не даёт. */
  key_logic_init(&k, 0x2, 60000);
  key_logic_advance(&k, 62000, false);
  CHECK(empty());
  key_logic_sample(&k, 0x0, 62100, false);
  key_logic_advance(&k, 62200, false);
  CHECK(empty());

  /* Переполнение uint32 времени. */
  key_logic_init(&k, 0, 0xFFFFFF00u);
  key_logic_sample(&k, 0x2, 0xFFFFFFF0u, false);
  key_logic_sample(&k, 0x0, 0x00000100u, false);
  key_logic_advance(&k, 0x00000200u, false);
  CHECK(take() == PURRGO_BTN_KEY2_SHORT);

  /* Переполнение очереди считается. */
  key_logic_init(&k, 0, 0);
  {
    uint32_t t = 100;
    for (int i = 0; i < 20; i++)
    {
      key_logic_sample(&k, 0x1, t, false);
      t += 100;
      key_logic_sample(&k, 0x0, t, false);
      t += 100;
      key_logic_advance(&k, t, false);
    }
  }
  CHECK(k.dropped == 4);

  printf(fails ? "key_logic_test: %d FAILED\n" : "key_logic_test: ok\n", fails);
  return fails != 0;
}
