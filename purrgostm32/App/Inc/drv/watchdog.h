/*
 * Независимый сторожевой таймер IWDG. Шаг 8.2 плана (Plan.md).
 *
 * IWDG тактируется LSI (32 кГц), на нём же идёт таймбаза LPTIM1, отдельного генератора не нужно. Запуск необратим до
 * сброса, поэтому MX_IWDG_Init() в main.c не вызывается (CubeMX: Do Not Generate Function Call): генерируемые параметры
 * дают таймаут 0.5 с. Вместо него purrgo_iwdg_start() задаёт предделитель 256 и reload по PURRGO_STAGE8_IWDG_S.
 *
 * Счётчик идёт и в Stop 2 (так оставлено по умолчанию в option byte IWDG_STOP = 1): МК, который заснул и не проснулся
 * (потерян будильник, зависание при входе в сон), сбрасывается и продолжает работу. Поэтому main.c ограничивает будильник
 * половиной таймаута и включает его всегда; цена в простое не видна на мультиметре (0.27 мА с IWDG и без, замеры 8.2).
 *
 *   -DPURRGO_STAGE8_IWDG_S=N   таймаут IWDG, с (1..32, по умолчанию 32); 0 - IWDG не запускается (для отладки с
 *                              остановкой на точках останова: при запущенном IWDG остановка дольше таймаута - сброс).
 *
 * Блокирующие операции в главном цикле должны укладываться в таймаут, иначе внутри них нужно звать purrgo_iwdg_refresh().
 */
#ifndef PURRGO_WATCHDOG_H
#define PURRGO_WATCHDOG_H

#include <stdint.h>

#ifndef PURRGO_STAGE8_IWDG_S
#define PURRGO_STAGE8_IWDG_S 32
#endif
#if (PURRGO_STAGE8_IWDG_S) < 0 || (PURRGO_STAGE8_IWDG_S) > 32
#error "PURRGO_STAGE8_IWDG_S must be 0..32"
#endif
#if (PURRGO_STAGE8_IWDG_S) != 0
#define PURRGO_IWDG_ENABLED 1
#else
#define PURRGO_IWDG_ENABLED 0
#endif

/* Запомнить причину сброса (RCC->CSR до очистки флагов): при сбросе от IWDG строка в лог. */
void purrgo_iwdg_note_reset(uint32_t rcc_csr);

/* Запустить IWDG (при PURRGO_STAGE8_IWDG_S = 0 только строка в лог). */
void purrgo_iwdg_start(void);

/* Сбросить счётчик (пусто, пока IWDG не запущен). Вызывать из главного цикла после каждого пробуждения. */
void purrgo_iwdg_refresh(void);

#endif /* PURRGO_WATCHDOG_H */
