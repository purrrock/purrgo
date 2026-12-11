/*
 * Кнопки K1..K4: кольцо фронтов из EXTI и разбор по key_logic.c. См. buttons.h.
 */
#include "buttons.h"

#include "key_logic.h"
#include "main.h"

#define BUTTONS_EXTI_PINS (K1_Pin | K2_Pin | K3_Pin | K4_Pin)
/* Фронтов в кольце: нажатие с дребезгом даёт десяток, запас на секунды без разбора. Переполнение: теряются старые, текущий
 * уровень всё равно читается при разборе. */
#define EDGE_RING_SIZE 32U

typedef struct
{
  uint32_t t_ms;
  uint8_t  mask;
} edge_t;

static key_logic_t s_kl;
static edge_t s_ring[EDGE_RING_SIZE];
static volatile uint8_t s_ring_head;    /* самый старый */
static volatile uint8_t s_ring_count;
static uint32_t s_ring_lost;

/* Нажатые кнопки по текущим уровням пинов: бит i = K(i+1) в Low. */
static uint8_t read_mask(void)
{
  uint8_t m = 0U;

  if (HAL_GPIO_ReadPin(K1_GPIO_Port, K1_Pin) == GPIO_PIN_RESET)
  {
    m |= 0x1U;
  }
  if (HAL_GPIO_ReadPin(K2_GPIO_Port, K2_Pin) == GPIO_PIN_RESET)
  {
    m |= 0x2U;
  }
  if (HAL_GPIO_ReadPin(K3_GPIO_Port, K3_Pin) == GPIO_PIN_RESET)
  {
    m |= 0x4U;
  }
  if (HAL_GPIO_ReadPin(K4_GPIO_Port, K4_Pin) == GPIO_PIN_RESET)
  {
    m |= 0x8U;
  }
  return m;
}

void purrgo_buttons_init(void)
{
  const uint32_t primask = __get_PRIMASK();

  __disable_irq();
  s_ring_head = 0U;
  s_ring_count = 0U;
  s_ring_lost = 0U;
  key_logic_init(&s_kl, read_mask(), HAL_GetTick());
  __set_PRIMASK(primask);
}

bool purrgo_buttons_edge_isr(uint16_t gpio_pin)
{
  if ((gpio_pin & BUTTONS_EXTI_PINS) == 0U)
  {
    return false;
  }

  const uint8_t mask = read_mask();
  const uint32_t now = HAL_GetTick();

  /* Тот же уровень, что в последней записи, ничего не добавляет (второй фронт короткого дребезга). */
  if (s_ring_count != 0U && s_ring[(uint8_t)((s_ring_head + s_ring_count - 1U) % EDGE_RING_SIZE)].mask == mask)
  {
    return true;
  }
  if (s_ring_count >= EDGE_RING_SIZE)
  {
    s_ring_head = (uint8_t)((s_ring_head + 1U) % EDGE_RING_SIZE);
    s_ring_count--;
    s_ring_lost++;
  }
  s_ring[(uint8_t)((s_ring_head + s_ring_count) % EDGE_RING_SIZE)] = (edge_t){.t_ms = now, .mask = mask};
  s_ring_count++;
  return true;
}

void purrgo_buttons_service(bool combo_enabled)
{
  edge_t local[EDGE_RING_SIZE];
  uint8_t n;
  uint8_t cur;
  uint32_t now;

  /* Кольцо, уровни и время берутся одним куском: фронт, пришедший позже, получит метку не раньше now и разберётся в
   * следующий раз, времена в key_logic не убывают. */
  const uint32_t primask = __get_PRIMASK();

  __disable_irq();
  n = s_ring_count;
  for (uint8_t i = 0U; i < n; i++)
  {
    local[i] = s_ring[(uint8_t)((s_ring_head + i) % EDGE_RING_SIZE)];
  }
  s_ring_head = 0U;
  s_ring_count = 0U;
  cur = read_mask();
  now = HAL_GetTick();
  __set_PRIMASK(primask);

  for (uint8_t i = 0U; i < n; i++)
  {
    key_logic_sample(&s_kl, local[i].mask, local[i].t_ms, combo_enabled);
  }
  /* Текущий уровень: страховка от потерянного фронта (переполнение кольца, фронт при выключенном EXTI). */
  key_logic_sample(&s_kl, cur, now, combo_enabled);
}

bool purrgo_buttons_get_event(purrgo_btn_t *event)
{
  return key_logic_get_event(&s_kl, event);
}

bool purrgo_buttons_pending(void)
{
  return (s_ring_count != 0U) || (s_kl.count != 0U);
}

uint32_t purrgo_buttons_next_ms(bool combo_enabled)
{
  if (s_ring_count != 0U)
  {
    return 0U;
  }
  return key_logic_next_ms(&s_kl, HAL_GetTick(), combo_enabled);
}

const char *purrgo_buttons_event_name(purrgo_btn_t event)
{
  switch (event)
  {
    case PURRGO_BTN_KEY1_SHORT: return "K1 short";
    case PURRGO_BTN_KEY2_SHORT: return "K2 short";
    case PURRGO_BTN_KEY3_SHORT: return "K3 short";
    case PURRGO_BTN_KEY4_SHORT: return "K4 short";
    case PURRGO_BTN_KEY1_LONG:  return "K1 long";
    case PURRGO_BTN_KEY2_LONG:  return "K2 long";
    case PURRGO_BTN_KEY3_LONG:  return "K3 long";
    case PURRGO_BTN_KEY4_LONG:  return "K4 long";
    case PURRGO_BTN_COMBO_K1_K4: return "K1+K4 combo";
    default:                    return "?";
  }
}
