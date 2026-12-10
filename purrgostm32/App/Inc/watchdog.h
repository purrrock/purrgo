/*
 * Независимый сторожевой таймер IWDG. Шаг 8.2 плана (Plan.md).
 *
 * IWDG тактируется LSI (32 кГц), на нём же идёт таймбаза LPTIM1, отдельного генератора не нужно. Запуск необратим до
 * сброса, поэтому MX_IWDG_Init() в main.c не вызывается (CubeMX: Do Not Generate Function Call): генерируемые параметры
 * дают таймаут 0.5 с. Вместо него purrgo_iwdg_start() задаёт предделитель 256 и reload по PURRGO_STAGE8_IWDG_S.
 *
 *   -DPURRGO_STAGE8_IWDG_S=N          таймаут IWDG, с (1..32, 0 - IWDG не запускается, по умолчанию 0);
 *   -DPURRGO_STAGE8_IWDG_STOP_RUN=0   0 - счётчик замирает в Stop (option byte IWDG_STOP = 0), 1 - считает в Stop
 *                                     (по умолчанию). Если option byte отличается от заказанного, purrgo_iwdg_start()
 *                                     один раз перепрограммирует его и перезапускает МК (OBL launch); без IWDG_S
 *                                     option byte не трогается.
 *
 * Если счётчик идёт в Stop 2, МК обязан просыпаться чаще таймаута: main.c ограничивает будильник половиной
 * PURRGO_STAGE8_IWDG_S (и включает будильник всегда). Если счётчик в Stop стоит, сон может быть любой длины, а таймаут
 * относится ко времени в Run между purrgo_iwdg_refresh().
 */
#ifndef PURRGO_WATCHDOG_H
#define PURRGO_WATCHDOG_H

#include <stdint.h>

#ifndef PURRGO_STAGE8_IWDG_S
#define PURRGO_STAGE8_IWDG_S 0
#endif
#ifndef PURRGO_STAGE8_IWDG_STOP_RUN
#define PURRGO_STAGE8_IWDG_STOP_RUN 1
#endif
#if (PURRGO_STAGE8_IWDG_S) < 0 || (PURRGO_STAGE8_IWDG_S) > 32
#error "PURRGO_STAGE8_IWDG_S must be 0..32"
#endif
/* 1, если IWDG запущен и считает в Stop 2 (МК надо будить не реже половины таймаута). */
#if ((PURRGO_STAGE8_IWDG_S) != 0) && ((PURRGO_STAGE8_IWDG_STOP_RUN) != 0)
#define PURRGO_IWDG_COUNTS_IN_STOP 1
#else
#define PURRGO_IWDG_COUNTS_IN_STOP 0
#endif

/* Запомнить RCC->CSR при старте до сброса флагов (причина сброса: IWDG, option byte loader). Строка в лог при сбросе IWDG. */
void purrgo_iwdg_note_reset(uint32_t rcc_csr);

/* Запустить IWDG (при PURRGO_STAGE8_IWDG_S = 0 только строка в лог). Может перезапустить МК, см. выше. */
void purrgo_iwdg_start(void);

/* Сбросить счётчик (пусто, пока IWDG не запущен). Вызывать из главного цикла после каждого пробуждения. */
void purrgo_iwdg_refresh(void);

#endif /* PURRGO_WATCHDOG_H */
