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

/*
 * Шаг 4.4: -DPURRGO_STAGE4_GNSS_RX=1 - в каждом окне принимать NMEA (gnss_probe.h), определять тип старта и писать итог в
 * лог. Окно кончается через PURRGO_STAGE4_GNSS_HOLD_S секунд после первого фикса (0 - не раньше ON_S), но не позже
 * ON_S (ON_S в этом режиме - предельное ожидание фикса). Пока окно открыто, МК спит в Sleep, а не в Stop 2.
 * Пример (пауза между окнами 10 минут, ждать фикс до 5 минут):
 *   cmake --preset Release "-DCMAKE_C_FLAGS=-DPURRGO_STAGE4_GNSS_ON_S=300 -DPURRGO_STAGE4_GNSS_OFF_S=600 -DPURRGO_STAGE4_GNSS_RX=1"
 */
#ifndef PURRGO_STAGE4_GNSS_RX
#define PURRGO_STAGE4_GNSS_RX 0
#endif
#ifndef PURRGO_STAGE4_GNSS_HOLD_S
#define PURRGO_STAGE4_GNSS_HOLD_S 30
#endif
#if (PURRGO_STAGE4_GNSS_RX) && ((PURRGO_STAGE4_GNSS_ON_S) == 0)
#error "PURRGO_STAGE4_GNSS_RX needs PURRGO_STAGE4_GNSS_ON_S != 0"
#endif
#if (PURRGO_STAGE4_GNSS_HOLD_S) > 3600
#error "PURRGO_STAGE4_GNSS_HOLD_S must be 0..3600"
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
/* true - окно открыто и идёт приём NMEA: пока не PURRGO_STAGE7_GNSS_STOP, в Stop 2 нельзя, спать только в Sleep. */
bool purrgo_gnss_cycle_rx_active(void);
/* Шаг 7.3 (PURRGO_STAGE7_GNSS_STOP): перед входом в Stop 2 в окне, PRIMASK взведён. false - спать в Sleep. */
bool purrgo_gnss_cycle_stop_arm(void);
/* После сна в окне, PRIMASK взведён. */
void purrgo_gnss_cycle_stop_disarm(void);
#else
#define purrgo_gnss_cycle_init()    ((void)0)
#define purrgo_gnss_cycle_poll()    ((void)0)
#define purrgo_gnss_cycle_next_ms() PURRGO_GNSS_CYCLE_NO_EVENT
#define purrgo_gnss_cycle_rx_active() false
#define purrgo_gnss_cycle_stop_arm()  false
#define purrgo_gnss_cycle_stop_disarm() ((void)0)
#endif

#endif /* PURRGO_GNSS_CYCLE_H */
