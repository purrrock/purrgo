#ifndef PURRGO_WATCHDOG_H
#define PURRGO_WATCHDOG_H

/*
 * Зависание МК: независимый сторожевой таймер IWDG, перезапуск по HardFault и Error_Handler(),
 * защита от цикла перезагрузок (purrgo/boot_guard.h).
 *
 *   purrgo_wdg_boot_check()  - в начале purrgo_stm32_init(): причина сброса, счётчик аварийных
 *                              перезапусков подряд; true - порог достигнут, надо остановиться;
 *   purrgo_wdg_start()       - запустить IWDG (после этого остановить его нельзя до сброса);
 *   purrgo_wdg_kick()        - сбросить счётчик IWDG: главный цикл, HAL_Delay(), сон Stop 2;
 *   purrgo_wdg_service()     - главный цикл: kick и обнуление счётчика перезапусков после
 *                              PURRGO_BOOT_GUARD_HEALTHY_MS работы без сброса;
 *   purrgo_wdg_fault_reset() - HardFault, Error_Handler(): записать причину и перезапустить МК.
 *
 * IWDG тактируется от LSI (уже включён для таймбейза LPTIM1) и считает и в Stop 2 (если байт опций
 * IWDG_STOP не заморожен): между пробуждениями цикл Stop 2 тоже обязан сбрасывать счётчик, см.
 * PURRGO_WDG_STOP_KICK_MS в stop_mode.c. -DPURRGO_WATCHDOG=0 отключает IWDG (отладка).
 */

#include <stdbool.h>
#include <stdint.h>

#ifndef PURRGO_WATCHDOG
#define PURRGO_WATCHDOG 1
#endif

/* Тайм-аут IWDG, мс (по номинальному LSI 32 кГц, реальный на единицы процентов отличается). */
#ifndef PURRGO_WDG_TIMEOUT_MS
#define PURRGO_WDG_TIMEOUT_MS 25000U
#endif

/* Во время отладки с остановом по точкам IWDG замораживается (DBGMCU), чтобы не сбрасывать МК. */
#ifndef PURRGO_WDG_FREEZE_IN_DEBUG
#define PURRGO_WDG_FREEZE_IN_DEBUG 1
#endif

bool purrgo_wdg_boot_check(void);
void purrgo_wdg_start(void);
void purrgo_wdg_kick(void);
void purrgo_wdg_service(uint32_t now_ms);
void purrgo_wdg_fault_reset(void) __attribute__((noreturn));

#endif /* PURRGO_WATCHDOG_H */
