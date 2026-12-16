#ifndef PURRGO_BOOT_GUARD_H
#define PURRGO_BOOT_GUARD_H

/*
 * Защита от цикла перезагрузок. Зависание МК ловит сторожевой таймер (IWDG), HardFault и
 * Error_Handler() перезапускают прибор. Если после этого прибор снова зависает при каждом старте, то
 * бесконечная перезагрузка разряжает батареи. Счётчик подряд идущих аварийных перезапусков хранится
 * в регистре, переживающем сброс (STM32: TAMP BKP0R), и при достижении порога прибор не стартует, а
 * отключает всё и засыпает до выключателя батарей.
 *
 * Здесь только политика (без обращения к железу), платформа (purrgostm32/App/Src/drv/reset_guard.c) читает и
 * пишет регистр.
 *
 * Значение регистра: старшие 16 бит - метка (0xB007), младшие - счётчик. Любое другое значение
 * (питание только что подано, регистр не инициализирован) - счётчик 0.
 */

#include <stdbool.h>
#include <stdint.h>

/* Сколько аварийных перезапусков подряд останавливают прибор. */
#ifndef PURRGO_BOOT_GUARD_MAX
#define PURRGO_BOOT_GUARD_MAX 3U
#endif

/* Сколько прибор должен проработать без сброса, чтобы счётчик обнулился, мс. */
#ifndef PURRGO_BOOT_GUARD_HEALTHY_MS
#define PURRGO_BOOT_GUARD_HEALTHY_MS 300000UL
#endif

typedef enum {
    PURRGO_RESET_NORMAL = 0,   /* питание, кнопка сброса, программный сброс после выключения по K1 */
    PURRGO_RESET_WATCHDOG,     /* сработал сторожевой таймер: МК завис */
    PURRGO_RESET_FAULT         /* HardFault или Error_Handler(): прибор сам перезапустился */
} purrgo_reset_kind_t;

/* Счётчик из значения регистра (0, если метки нет). */
uint8_t purrgo_boot_guard_count(uint32_t stored);

/*
 * Старт прибора. Возвращает новое значение регистра. *halt = true - порог достигнут, стартовать нельзя.
 * Нормальный перезапуск обнуляет счётчик.
 */
uint32_t purrgo_boot_guard_on_boot(uint32_t stored, purrgo_reset_kind_t kind, bool* halt);

/* Прибор проработал PURRGO_BOOT_GUARD_HEALTHY_MS без сброса: счётчик в ноль. Возвращает значение регистра. */
uint32_t purrgo_boot_guard_on_healthy(uint32_t stored);

#endif /* PURRGO_BOOT_GUARD_H */
