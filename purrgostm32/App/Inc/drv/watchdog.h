/*
 * Независимый сторожевой таймер IWDG. Замеры: docs/power.md.
 *
 * IWDG тактируется LSI (32 кГц), на нём же идёт таймбаза LPTIM1, отдельного генератора не нужно. Запуск необратим до
 * сброса, поэтому MX_IWDG_Init() в main.c не вызывается (CubeMX: Do Not Generate Function Call): генерируемые параметры
 * дают таймаут 0.5 с. Вместо него purrgo_iwdg_start() задаёт предделитель 256 и reload по PURRGO_IWDG_TIMEOUT_S.
 *
 * Счётчик идёт и в Stop 2 (так оставлено по умолчанию в option byte IWDG_STOP = 1): МК, который заснул и не проснулся
 * (потерян будильник, зависание при входе в сон), сбрасывается и продолжает работу. Поэтому main.c ограничивает будильник
 * половиной таймаута и включает его всегда; цена в простое не видна на мультиметре (0.27 мА с IWDG и без, замеры 8.2).
 *
 *   -DPURRGO_IWDG_TIMEOUT_S=N   таймаут IWDG, с (1..32, по умолчанию 32); 0 - IWDG не запускается (для отладки с
 *                              остановкой на точках останова: при запущенном IWDG остановка дольше таймаута - сброс).
 *
 * Блокирующие операции в главном цикле должны укладываться в таймаут, иначе внутри них нужно звать purrgo_iwdg_refresh().
 */
#ifndef PURRGO_WATCHDOG_H
#define PURRGO_WATCHDOG_H

#include <stdint.h>

#ifndef PURRGO_IWDG_TIMEOUT_S
#define PURRGO_IWDG_TIMEOUT_S 32
#endif
#if (PURRGO_IWDG_TIMEOUT_S) < 0 || (PURRGO_IWDG_TIMEOUT_S) > 32
#error "PURRGO_IWDG_TIMEOUT_S must be 0..32"
#endif
#if (PURRGO_IWDG_TIMEOUT_S) != 0
#define PURRGO_IWDG_ENABLED 1
#else
#define PURRGO_IWDG_ENABLED 0
#endif

/*
 * Внедрение отказов для проверки защиты от зависаний на железе (TODO.md, P0). Только для замеров: в обычной сборке
 * PURRGO_FI = PURRGO_FI_NONE и код не входит в прошивку. Отказ наступает один раз через PURRGO_FI_DELAY_S секунд после
 * запуска главного цикла и повторяется при каждом старте (три аварийных старта подряд - останов, reset_guard.h).
 *
 *   -DPURRGO_FI=PURRGO_FI_HANG            зависание главного цикла: сброс по IWDG через PURRGO_IWDG_TIMEOUT_S
 *   -DPURRGO_FI=PURRGO_FI_HARDFAULT       UsageFault (вызов по адресу 0): метка в BKP1R и программный сброс
 *   -DPURRGO_FI=PURRGO_FI_STOP_NO_ALARM   Stop 2 без будильника и без линий пробуждения: сброс по IWDG, только если
 *                                         счётчик идёт в Stop 2 (IWDG_STOP = 1)
 *   -DPURRGO_FI_DELAY_S=N                 задержка, с (по умолчанию 20; больше PURRGO_BOOT_GUARD_HEALTHY_MS / 1000, чтобы
 *                                         проверить обнуление счётчика)
 *
 *   -DPURRGO_WAKE_DIAG=1                  строка `Stop2 wake: slept ... ms` после каждого сна дольше
 *                                         PURRGO_WAKE_DIAG_MIN_MS (1000 мс), с максимумом за время работы
 */
#define PURRGO_FI_NONE          0
#define PURRGO_FI_HANG          1
#define PURRGO_FI_HARDFAULT     2
#define PURRGO_FI_STOP_NO_ALARM 3

#ifndef PURRGO_FI
#define PURRGO_FI PURRGO_FI_NONE
#endif
#ifndef PURRGO_FI_DELAY_S
#define PURRGO_FI_DELAY_S 20
#endif
#ifndef PURRGO_WAKE_DIAG
#define PURRGO_WAKE_DIAG 0
#endif
#ifndef PURRGO_WAKE_DIAG_MIN_MS
#define PURRGO_WAKE_DIAG_MIN_MS 1000U
#endif
#if (PURRGO_FI) != (PURRGO_FI_NONE) && !(PURRGO_IWDG_ENABLED)
#error "PURRGO_FI needs the IWDG: do not combine with PURRGO_IWDG_TIMEOUT_S=0"
#endif

/* Внедрение отказа по PURRGO_FI; вызывать из главного цикла (пусто при PURRGO_FI_NONE). */
void purrgo_fi_service(uint32_t now_ms);

/* Запустить IWDG (при PURRGO_IWDG_TIMEOUT_S = 0 только строка в лог). */
void purrgo_iwdg_start(void);

/* Сбросить счётчик (пусто, пока IWDG не запущен). Вызывать из главного цикла после каждого пробуждения. */
void purrgo_iwdg_refresh(void);

#endif /* PURRGO_WATCHDOG_H */
