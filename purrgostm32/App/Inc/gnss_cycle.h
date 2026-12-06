/*
 * Шаг 4.3: циклическое включение GNSS ключом для замеров (диагностика, по умолчанию выключена).
 *
 * Включается флагом сборки -DPURRGO_STAGE4_GNSS_ON_S=<секунды> (0 - GNSS не включается никогда, весь код отсутствует).
 * Каждое окно: purrgo_gnss_power_on(), ждать ON_S секунд, purrgo_gnss_power_off(). Если задан
 * -DPURRGO_STAGE4_GNSS_OFF_S=<секунды>, через эту паузу окно повторяется (бесконечно), иначе окно одно: после него
 * GNSS остаётся выключенным. Между событиями МК спит в Stop 2 (будильник LPTIM1, см. main.c); приём UART на шаге 4.3
 * не запускается: PA2/PA3 остаются в Analog.
 *
 * Примеры сборки:
 *   cmake --preset Release -DCMAKE_C_FLAGS=-DPURRGO_STAGE4_GNSS_ON_S=600                                   (один раз на 10 мин)
 *   cmake --preset Release "-DCMAKE_C_FLAGS=-DPURRGO_STAGE4_GNSS_ON_S=60 -DPURRGO_STAGE4_GNSS_OFF_S=15"   (цикл 60 с / 15 с)
 *
 * Вызывать нельзя из прерываний (включение и выключение блокирующие).
 */
#ifndef PURRGO_GNSS_CYCLE_H
#define PURRGO_GNSS_CYCLE_H

#include <stdbool.h>
#include <stdint.h>

#ifndef PURRGO_STAGE4_GNSS_ON_S
#define PURRGO_STAGE4_GNSS_ON_S 0
#endif
#ifndef PURRGO_STAGE4_GNSS_OFF_S
#define PURRGO_STAGE4_GNSS_OFF_S 0
#endif
#if (PURRGO_STAGE4_GNSS_ON_S) > 86400 || (PURRGO_STAGE4_GNSS_OFF_S) > 86400
#error "PURRGO_STAGE4_GNSS_ON_S and PURRGO_STAGE4_GNSS_OFF_S must be 0..86400"
#endif

/* Результат purrgo_gnss_cycle_next_ms(), если ближайшего события нет. */
#define PURRGO_GNSS_CYCLE_NO_EVENT 0xFFFFFFFFU

#if PURRGO_STAGE4_GNSS_ON_S != 0
/* Один раз после старта: первое окно начинается сразу. */
void purrgo_gnss_cycle_init(void);
/* Из основного цикла на каждом проходе: смена состояния, когда подошёл срок. */
void purrgo_gnss_cycle_poll(void);
/* Через сколько мс нужно разбудить МК (1..), или PURRGO_GNSS_CYCLE_NO_EVENT. */
uint32_t purrgo_gnss_cycle_next_ms(void);
#else
#define purrgo_gnss_cycle_init()    ((void)0)
#define purrgo_gnss_cycle_poll()    ((void)0)
#define purrgo_gnss_cycle_next_ms() PURRGO_GNSS_CYCLE_NO_EVENT
#endif

#endif /* PURRGO_GNSS_CYCLE_H */
