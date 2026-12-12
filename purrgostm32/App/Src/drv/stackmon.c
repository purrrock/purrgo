/*
 * Контроль глубины стека закраской. См. stackmon.h.
 */
#include "stackmon.h"

#include <stdbool.h>

/* Символы линкера (STM32U585xx_PURRGO.ld). */
extern uint32_t _end;
extern uint32_t _estack;
extern uint32_t _Min_Heap_Size;

#define PAINT_WORD   0xC5C5C5C5UL
#define PAINT_MARGIN 128U   /* запас под текущий SP: функция paint сама и её вызывающий */

static uint32_t *s_bottom;   /* нижняя граница закраски */
static uint32_t *s_top;      /* верхняя граница (не включая) */
static uint32_t *s_low;      /* самое низкое слово, где закраска уже стёрта (при старте s_top) */
static bool s_painted;

void purrgo_stack_paint(void)
{
  uint32_t *sp = (uint32_t *)__builtin_frame_address(0);

  s_bottom = (uint32_t *)((uint32_t)&_end + (uint32_t)(uintptr_t)&_Min_Heap_Size);
  s_top = (uint32_t *)((uint32_t)sp - PAINT_MARGIN);
  if (s_top <= s_bottom)
  {
    return;
  }
  for (uint32_t *p = s_bottom; p < s_top; p++)
  {
    *p = PAINT_WORD;
  }
  s_low = s_top;
  s_painted = true;
}

/* Самое глубокое тронутое слово: первое не закрашенное, если идти от нижней границы вверх. Между кадрами стека остаются
 * нетронутые слова (выравнивание, неинициализированные локальные), поэтому "вниз от вершины, пока тронуто" ошибается. Глубина
 * только растёт, поэтому дальше s_low идти не нужно. */
static void scan(void)
{
  if (!s_painted)
  {
    return;
  }

  uint32_t *p = s_bottom;

  while ((p < s_low) && (*p == PAINT_WORD))
  {
    p++;
  }
  s_low = p;
}

uint32_t purrgo_stack_used(void)
{
  if (!s_painted)
  {
    return 0U;
  }
  scan();
  return (uint32_t)((uint32_t)&_estack - (uint32_t)s_low);
}

uint32_t purrgo_stack_free(void)
{
  if (!s_painted)
  {
    return 0U;
  }
  scan();
  return (uint32_t)((uint32_t)s_low - (uint32_t)s_bottom);
}
