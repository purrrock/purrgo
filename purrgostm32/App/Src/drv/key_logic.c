/*
 * Логика кнопок по меткам времени. См. key_logic.h.
 */
#include "key_logic.h"

#include <stddef.h>

static uint32_t since(uint32_t now, uint32_t then)
{
  return (uint32_t)(now - then);
}

static void queue_put(key_logic_t *k, purrgo_btn_t ev)
{
  if (k->count >= KEY_LOGIC_QUEUE_SIZE)
  {
    k->dropped++;
    return;
  }
  k->queue[(uint8_t)((k->head + k->count) % KEY_LOGIC_QUEUE_SIZE)] = ev;
  k->count++;
}

static purrgo_btn_t short_event(unsigned i)
{
  static const purrgo_btn_t ev[KEY_LOGIC_KEYS] = {PURRGO_BTN_KEY1_SHORT, PURRGO_BTN_KEY2_SHORT, PURRGO_BTN_KEY3_SHORT,
                                                  PURRGO_BTN_KEY4_SHORT};
  return ev[i];
}

static purrgo_btn_t long_event(unsigned i)
{
  static const purrgo_btn_t ev[KEY_LOGIC_KEYS] = {PURRGO_BTN_KEY1_LONG, PURRGO_BTN_KEY2_LONG, PURRGO_BTN_KEY3_LONG,
                                                  PURRGO_BTN_KEY4_LONG};
  return ev[i];
}

void key_logic_init(key_logic_t *k, uint8_t pressed_mask, uint32_t now_ms)
{
  pressed_mask &= (uint8_t)((1U << KEY_LOGIC_KEYS) - 1U);
  k->raw = pressed_mask;
  k->stable = pressed_mask;
  k->consumed = pressed_mask;   /* удерживаемая со старта кнопка событий не даёт */
  k->combo_done = false;
  for (unsigned i = 0U; i < KEY_LOGIC_KEYS; i++)
  {
    k->changed_ms[i] = now_ms;
    k->press_ms[i] = now_ms;
  }
  k->head = 0U;
  k->count = 0U;
  k->dropped = 0U;
}

void key_logic_advance(key_logic_t *k, uint32_t now_ms, bool combo_enabled)
{
  for (unsigned i = 0U; i < KEY_LOGIC_KEYS; i++)
  {
    const uint8_t bit = (uint8_t)(1U << i);

    /* Debounce закончился: новый уровень становится стабильным (в момент changed + debounce, а не now). */
    if (((k->raw ^ k->stable) & bit) != 0U && since(now_ms, k->changed_ms[i]) >= KEY_LOGIC_DEBOUNCE_MS)
    {
      const uint32_t at = k->changed_ms[i] + KEY_LOGIC_DEBOUNCE_MS;

      if ((k->raw & bit) != 0U)
      {
        k->stable |= bit;
        k->press_ms[i] = at;
        k->consumed &= (uint8_t)~bit;
      }
      else
      {
        k->stable &= (uint8_t)~bit;
        if ((k->consumed & bit) == 0U)
        {
          queue_put(k, short_event(i));
        }
        k->consumed &= (uint8_t)~bit;
      }
    }

    /* LONG: кнопка стабильно нажата и ещё держится (отпускание, ждущее debounce, длинным нажатие не делает). */
    if ((k->stable & bit) != 0U && (k->raw & bit) != 0U && (k->consumed & bit) == 0U &&
        since(now_ms, k->press_ms[i]) >= PURRGO_BTN_LONG_PRESS_MS)
    {
      k->consumed |= bit;
      queue_put(k, long_event(i));
    }
  }

  /* K1+K4: оба удерживаются стабильно, отсчёт от нажатия последней. */
  if ((k->stable & 0x09U) != 0x09U)
  {
    if ((k->stable & 0x09U) == 0U)
    {
      k->combo_done = false;
    }
  }
  else if (combo_enabled && !k->combo_done && (k->raw & 0x09U) == 0x09U)
  {
    const uint32_t later = ((int32_t)(k->press_ms[0] - k->press_ms[3]) > 0) ? k->press_ms[0] : k->press_ms[3];

    if (since(now_ms, later) >= PURRGO_BTN_COMBO_HOLD_MS)
    {
      k->combo_done = true;
      k->consumed |= 0x09U;
      queue_put(k, PURRGO_BTN_COMBO_K1_K4);
    }
  }
}

void key_logic_sample(key_logic_t *k, uint8_t pressed_mask, uint32_t t_ms, bool combo_enabled)
{
  pressed_mask &= (uint8_t)((1U << KEY_LOGIC_KEYS) - 1U);
  key_logic_advance(k, t_ms, combo_enabled);

  const uint8_t diff = (uint8_t)(k->raw ^ pressed_mask);

  for (unsigned i = 0U; i < KEY_LOGIC_KEYS; i++)
  {
    if ((diff & (1U << i)) != 0U)
    {
      k->changed_ms[i] = t_ms;
    }
  }
  k->raw = pressed_mask;
}

uint32_t key_logic_next_ms(const key_logic_t *k, uint32_t now_ms, bool combo_enabled)
{
  uint32_t best = KEY_LOGIC_NEVER;

  if (k->count != 0U)
  {
    return 0U;
  }

  for (unsigned i = 0U; i < KEY_LOGIC_KEYS; i++)
  {
    const uint8_t bit = (uint8_t)(1U << i);
    uint32_t due_in = KEY_LOGIC_NEVER;

    if (((k->raw ^ k->stable) & bit) != 0U)
    {
      const uint32_t el = since(now_ms, k->changed_ms[i]);
      due_in = (el >= KEY_LOGIC_DEBOUNCE_MS) ? 0U : (KEY_LOGIC_DEBOUNCE_MS - el);
    }
    else if ((k->stable & bit) != 0U && (k->raw & bit) != 0U && (k->consumed & bit) == 0U)
    {
      const uint32_t el = since(now_ms, k->press_ms[i]);
      due_in = (el >= PURRGO_BTN_LONG_PRESS_MS) ? 0U : (PURRGO_BTN_LONG_PRESS_MS - el);
    }
    if (due_in < best)
    {
      best = due_in;
    }
  }

  if (combo_enabled && !k->combo_done && (k->stable & 0x09U) == 0x09U && (k->raw & 0x09U) == 0x09U)
  {
    const uint32_t later = ((int32_t)(k->press_ms[0] - k->press_ms[3]) > 0) ? k->press_ms[0] : k->press_ms[3];
    const uint32_t el = since(now_ms, later);
    const uint32_t due_in = (el >= PURRGO_BTN_COMBO_HOLD_MS) ? 0U : (PURRGO_BTN_COMBO_HOLD_MS - el);

    if (due_in < best)
    {
      best = due_in;
    }
  }
  return best;
}

bool key_logic_get_event(key_logic_t *k, purrgo_btn_t *event)
{
  if (event == NULL || k->count == 0U)
  {
    return false;
  }
  *event = k->queue[k->head];
  k->head = (uint8_t)((k->head + 1U) % KEY_LOGIC_QUEUE_SIZE);
  k->count--;
  return true;
}
