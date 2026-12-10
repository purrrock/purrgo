/*
 * Шаг 9.1.3: системное время для ядра (purrgo/system_time.h).
 *
 * HAL_GetTick() читает свободно идущий счётчик LPTIM1 (LSI, 1 кГц, см. drv/timebase.h): время идёт и в Stop 2.
 * Между двумя вызовами должно пройти меньше 65 с (16-битный счётчик), иначе старшие разряды теряются: главный цикл
 * обязан просыпаться чаще (шаг 9.1.10).
 */
#include "purrgo/system_time.h"

#include "main.h"

uint32_t purrgo_system_time_ms(void)
{
  return HAL_GetTick();
}
