/*
 * Шаг 9.1.19: защита от цикла перезагрузок на STM32 (политика - purrgo/boot_guard.h ядра, там же описание). Перенесено из
 * old-stm32-final:stm32/port/power/watchdog.c (purrgo_wdg_boot_check, purrgo_wdg_service, purrgo_wdg_fault_reset).
 *
 * Регистры, переживающие сброс МК (TAMP, домен резервного питания; при снятии батарей обнуляются):
 *   BKP0R  счётчик аварийных перезапусков подряд (метка 0xB007 и счётчик, формат - boot_guard.h);
 *   BKP1R  метка \"перезапуск по HardFault / Error_Handler\": отличает его от обычного программного сброса (K1 после POWER OFF).
 * Причины аварийного перезапуска: зависание МК (IWDG, drv/watchdog.c) и сбой (HardFault, MemManage, BusFault, UsageFault,
 * Error_Handler(): purrgo_reset_guard_fault_reset()). PURRGO_BOOT_GUARD_MAX подряд: прибор не стартует, а отключает всё и
 * засыпает в Stop 2 без источников пробуждения до выключателя батарей (purrgo_reset_guard_halt()). Нормальный запуск
 * обнуляет счётчик; работа PURRGO_BOOT_GUARD_HEALTHY_MS без сброса - тоже.
 *
 * Порядок в main.c: purrgo_reset_guard_early() сразу после перевода линий в безопасное состояние (до проверки таймбазы:
 * не запустившаяся таймбаза - тоже аварийный перезапуск и должна считаться); purrgo_reset_guard_log() после запуска лога;
 * purrgo_reset_guard_halt(), если early() вернула true; purrgo_reset_guard_service() на каждом проходе главного цикла.
 */
#ifndef PURRGO_RESET_GUARD_H
#define PURRGO_RESET_GUARD_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Причина сброса (по RCC_CSR и метке BKP1R) и счётчик аварийных перезапусков. Флаги сброса RCC очищаются. Без лога и без
 * HAL_GetTick(): может вызываться до запуска таймбазы. true - порог достигнут, стартовать нельзя.
 */
bool purrgo_reset_guard_early(uint32_t rcc_csr);

/* Строки в лог: причина сброса, счётчик, останов. Отсчёт PURRGO_BOOT_GUARD_HEALTHY_MS начинается здесь. */
void purrgo_reset_guard_log(void);

/* Каждый проход главного цикла: после PURRGO_BOOT_GUARD_HEALTHY_MS работы счётчик обнуляется. */
void purrgo_reset_guard_service(uint32_t now_ms);

/* HardFault, MemManage, BusFault, UsageFault, Error_Handler(): метка, программный сброс. Не возвращается. */
void purrgo_reset_guard_fault_reset(void) __attribute__((noreturn));

/*
 * Останов: излучатель в Low, GNSS выключен, аналог панели выключен принудительно и HAT спит, светодиод погашен, затем Stop 2
 * без источников пробуждения (IWDG ещё не запущен). Выход - выключатель батарей. Не возвращается.
 */
void purrgo_reset_guard_halt(void) __attribute__((noreturn));

#endif /* PURRGO_RESET_GUARD_H */
