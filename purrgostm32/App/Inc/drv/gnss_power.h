/*
 * Питание GNSS через ключ MT9700-N (шаг 4.1): GNSS_PWR (PB5) - EN ключа на VCC модуля, GNSS_EN (PB0) - EN модуля.
 * Схема и обоснование порядка - docs/hardware.md, «Ключ питания GNSS (MT9700-N)».
 *
 * Правила (единственное место в прошивке, где пишутся PB0 и PB5):
 *   - GNSS_EN = High только при GNSS_PWR = High: High на EN модуля без VCC превращается в ток через защитные диоды;
 *   - включение: PB5 High, пауза PURRGO_GNSS_PWR_ON_EN_DELAY_MS, PB0 High;
 *   - выключение: PB0 Low, линии UART (PA2/PA3) в Analog (Hi-Z), пауза PURRGO_GNSS_PWR_OFF_DELAY_MS, PB5 Low;
 *   - между снятием и подачей VCC выдерживается PURRGO_GNSS_PWR_MIN_OFF_MS (VCC модуля должен успеть упасть);
 *   - PA2/PA3 при выключенном ключе всегда Analog: выход ключа в выключенном состоянии подтянут к земле (200 Ом), High
 *     на PA2 дал бы порядка 13 мА. На шаге 4.1 LPUART1 ещё нет и обе линии уже Analog из MX_GPIO_Init(); когда появится
 *     LPUART1 (этап 7), purrgo_gnss_power_off() по-прежнему возвращает их в Analog.
 *
 * Функции блокирующие (HAL_Delay), вызывать из основного цикла, не из прерываний. Нужна работающая таймбаза
 * (HAL_GetTick(), см. timebase.h). Уровни PB0 и PB5 в Stop 2 сохраняются сами.
 */
#ifndef PURRGO_GNSS_POWER_H
#define PURRGO_GNSS_POWER_H

#include <stdbool.h>
#include <stdint.h>

/* Пауза между PB5 High и PB0 High, мс: VCC за ключом нарастает около 120 мкс (MT9700 Rev 2.1). Подбирается замером. */
#ifndef PURRGO_GNSS_PWR_ON_EN_DELAY_MS
#define PURRGO_GNSS_PWR_ON_EN_DELAY_MS 5U
#endif

/* Пауза между PB0 Low и PB5 Low, мс (рекомендация 50-100 мс: модуль успевает закончить работу). */
#ifndef PURRGO_GNSS_PWR_OFF_DELAY_MS
#define PURRGO_GNSS_PWR_OFF_DELAY_MS 100U
#endif

/*
 * Наименьшее время с выключенным ключом (от PB5 Low до следующего PB5 High), мс: время спада VCC модуля ниже 0,5 В.
 * Принято 250 мс (как для карты microSD в старом проекте); осциллографом пока не проверено (пункт в TODO.md).
 */
#ifndef PURRGO_GNSS_PWR_MIN_OFF_MS
#define PURRGO_GNSS_PWR_MIN_OFF_MS 250U
#endif

/*
 * Только для теста BBR (шаг 4.4): 1 - выключение «резко», VCC снимается при EN модуля = High (PB5 Low первым, PB0 Low
 * следом, микросекунды, без паузы PURRGO_GNSS_PWR_OFF_DELAY_MS). По умолчанию 0: сначала EN, потом VCC (docs/hardware.md).
 * В обычной прошивке не использовать: EN в High при пропадающем VCC уводит ток через защитные диоды модуля.
 */
#ifndef PURRGO_GNSS_PWR_OFF_ABRUPT
#define PURRGO_GNSS_PWR_OFF_ABRUPT 0
#endif

/*
 * Перевести GNSS в выключенное состояние: PB0 Low, PA2/PA3 Analog, PB5 Low. Безопасно вызывать сколько угодно раз и
 * в любом состоянии (в том числе первым вызовом после сброса, когда состояние ключа неизвестно: пауза
 * PURRGO_GNSS_PWR_OFF_DELAY_MS выдерживается только если GNSS был включён этим модулем).
 */
void purrgo_gnss_power_off(void);

/*
 * Включить GNSS: PB5 High, пауза, PB0 High. Если ключ был выключен недавно, сначала ждёт до
 * PURRGO_GNSS_PWR_MIN_OFF_MS. Повторный вызов при включённом GNSS ничего не делает. Приём UART не запускает.
 */
void purrgo_gnss_power_on(void);

/* true - GNSS включён purrgo_gnss_power_on() (PB5 и PB0 в High). */
bool purrgo_gnss_power_is_on(void);

#endif /* PURRGO_GNSS_POWER_H */
