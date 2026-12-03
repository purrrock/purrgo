/*
 * Таймбаза HAL на LPTIM1 вместо SysTick, он же будильник для выхода из Stop 2.
 *
 * HAL_GetTick()/HAL_Delay() читают свободно идущий счётчик LPTIM1 (тактирование LSI 32 кГц, предделитель /32
 * -> 1 кГц, 1 тик = 1 мс). Прерываний у таймбазы нет, поэтому МК не просыпается 1000 раз в секунду, а счётчик
 * идёт и в Stop 2: после сна время HAL не нужно "добирать".
 *
 * SysTick не используется: HAL_InitTick() переопределена в timebase.c (CubeMX оставляет Timebase Source =
 * SysTick), SysTick_Handler из stm32u5xx_it.c никогда не вызывается, HAL_SuspendTick()/HAL_ResumeTick()
 * ничего не делают.
 *
 * Тот же LPTIM1 даёт и будильник (канал сравнения CC1). Точность хода - точность LSI (единицы процентов,
 * без калибровки); время HAL нужно для таймаутов и периодических задач.
 */
#ifndef PURRGO_TIMEBASE_H
#define PURRGO_TIMEBASE_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Счётчик LPTIM1 16-битный: на 1 кГц он переполняется каждые 65,536 с. Старшие разряды HAL_GetTick() набираются
 * при самом чтении, без прерывания переполнения, поэтому между двумя вызовами HAL_GetTick() должно пройти
 * меньше этого времени (с запасом).
 */
#define PURRGO_TIMEBASE_MAX_GAP_MS 60000U

/* Наибольший будильник, мс (половина периода счётчика). */
#define PURRGO_TIMEBASE_WAKE_MAX_MS 32767U

/* true - LPTIM1 запущен и HAL_GetTick() идёт. */
bool purrgo_timebase_ready(void);

/*
 * Поставить будильник на ms миллисекунд вперёд (1..PURRGO_TIMEBASE_WAKE_MAX_MS). Линия NVIC LPTIM1 включена
 * всегда. Вызывать при взведённом PRIMASK (__disable_irq()): прерывание не выполняется, но будит из WFI / Stop 2;
 * обработчик отработает после __enable_irq().
 *
 * false - будильник не поставлен (таймбаза не запущена, сбой синхронизации или срок уже прошёл, пока
 * записывался регистр сравнения): спать нельзя, нужен следующий проход цикла. После WFI вызвать
 * purrgo_timebase_wake_disarm().
 */
bool purrgo_timebase_wake_arm(uint32_t ms);

/* Снять флаг сравнения после сна (ожидающее прерывание NVIC остаётся, обработчик его погасит). */
void purrgo_timebase_wake_disarm(void);

/* Сколько раз выполнялся обработчик LPTIM1 (будильник и совпадения на переполнении): для диагностики. */
uint32_t purrgo_timebase_irq_count(void);

#endif /* PURRGO_TIMEBASE_H */
