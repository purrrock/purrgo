/*
 * Шаг 9.1.9: кнопки K1..K4 (E-Ink HAT: PA0, PA1, PC14, PC15, на GND, подтяжка вверх, EXTI по обоим фронтам из CubeMX).
 *
 * Прерывание EXTI только кладёт в кольцо уровни всех четырёх кнопок с меткой времени (HAL_GetTick()). Главный цикл вызывает
 * purrgo_buttons_service(): кольцо разбирается по меткам (key_logic.c), поэтому нажатия во время долгого кадра не теряются.
 * Опроса по таймеру нет: МК будят фронты, а между ними - только срок debounce или LONG (purrgo_buttons_next_ms()).
 * Кнопка, удерживаемая после LONG, будильника не требует до отпускания.
 */
#ifndef PURRGO_BUTTONS_H
#define PURRGO_BUTTONS_H

#include <stdbool.h>
#include <stdint.h>

#include "purrgo/app_fsm.h"

/* Начальное состояние по текущим уровням. Вызывать после MX_GPIO_Init(). */
void purrgo_buttons_init(void);

/* Из HAL_GPIO_EXTI_Falling/Rising_Callback(): true - пин относится к K1..K4 и фронт записан. */
bool purrgo_buttons_edge_isr(uint16_t gpio_pin);

/* Разобрать накопленные фронты и довести часы до текущего момента. combo_enabled - режим трекера с выключенным экраном. */
void purrgo_buttons_service(bool combo_enabled);

bool purrgo_buttons_get_event(purrgo_btn_t *event);

/* true - есть необработанные фронты или события: спать нельзя. Вызывать при взведённом PRIMASK перед сном. */
bool purrgo_buttons_pending(void);

/* Через сколько мс кнопкам нужен вызов purrgo_buttons_service() (UINT32_MAX - только по фронту). */
uint32_t purrgo_buttons_next_ms(bool combo_enabled);

/* Лог-имя события для диагностики. */
const char *purrgo_buttons_event_name(purrgo_btn_t event);

#endif /* PURRGO_BUTTONS_H */
