/*
 * Шаг 9.1.9: логика кнопок без обращения к железу (debounce, SHORT/LONG, комбинация K1+K4, очередь событий).
 *
 * Работает по меткам времени фронтов, а не по моменту опроса: драйвер (buttons.c) кладёт в кольцо каждый фронт EXTI с
 * временем и уровнями всех кнопок, а главный цикл разбирает их потом. Поэтому нажатие во время долгого кадра карты (секунды)
 * не теряется и не превращается в другое: SHORT, LONG и debounce считаются так, будто цикл не отвлекался.
 *
 * Время - мс (uint32_t, переполнение допустимо). Маска кнопок: бит i = кнопка K(i+1) нажата. Хост-тест - tests/key_logic_test.c.
 */
#ifndef PURRGO_KEY_LOGIC_H
#define PURRGO_KEY_LOGIC_H

#include <stdbool.h>
#include <stdint.h>

#include "purrgo/app_fsm.h"

#define KEY_LOGIC_KEYS          4U
#define KEY_LOGIC_DEBOUNCE_MS   20U
#define KEY_LOGIC_QUEUE_SIZE    16U
#define KEY_LOGIC_NEVER         UINT32_MAX

typedef struct
{
  uint8_t  raw;                          /* последняя маска, пришедшая от железа (ещё не debounce) */
  uint8_t  stable;                       /* маска после debounce */
  uint8_t  consumed;                     /* бит i: для текущего нажатия i уже был LONG или комбинация (SHORT не будет) */
  bool     combo_done;                   /* комбинация для текущего удержания выдана */
  uint32_t changed_ms[KEY_LOGIC_KEYS];   /* когда raw этой кнопки менялся в последний раз */
  uint32_t press_ms[KEY_LOGIC_KEYS];     /* когда нажатие стало стабильным */
  purrgo_btn_t queue[KEY_LOGIC_QUEUE_SIZE];
  uint8_t  head;
  uint8_t  count;
  uint32_t dropped;                      /* событий потеряно из-за переполнения очереди */
} key_logic_t;

/* Начальное состояние по уровням на момент старта. Уже нажатая кнопка событий не даёт, пока её не отпустят. */
void key_logic_init(key_logic_t *k, uint8_t pressed_mask, uint32_t now_ms);

/* Довести внутренние часы до now_ms: закончившийся debounce, LONG, комбинация. Метки времени должны не убывать. */
void key_logic_advance(key_logic_t *k, uint32_t now_ms, bool combo_enabled);

/* Новые уровни кнопок в момент t_ms (сначала часы доводятся до t_ms). */
void key_logic_sample(key_logic_t *k, uint8_t pressed_mask, uint32_t t_ms, bool combo_enabled);

/* Через сколько мс нужно снова вызвать key_logic_advance(): 0 - событие в очереди или срок уже наступил,
 * KEY_LOGIC_NEVER - все кнопки покоятся или удерживаются после LONG (до следующего фронта ничего не произойдёт). */
uint32_t key_logic_next_ms(const key_logic_t *k, uint32_t now_ms, bool combo_enabled);

bool key_logic_get_event(key_logic_t *k, purrgo_btn_t *event);

#endif /* PURRGO_KEY_LOGIC_H */
