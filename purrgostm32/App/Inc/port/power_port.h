/*
 * Шаг 9.1.16: питание на STM32 за интерфейсами ядра purrgo/battery.h, purrgo/supply.h и purrgo/power.h: батарея
 * (drv/batt_adc.h), признак 5 В (PWR_SRC), PVD, размонтирование SD и POWER OFF. Здесь - то, что нужно main.c и
 * главному циклу сверх них.
 */
#ifndef PURRGO_POWER_PORT_H
#define PURRGO_POWER_PORT_H

#include <stdint.h>

/* 0 - PVD не включается (сравнение тока), purrgo_platform_supply_low() всегда false. */
#ifndef PURRGO_SUPPLY_PVD
#define PURRGO_SUPPLY_PVD 1
#endif

/* Порог PVD: PWR_PVDLEVEL_5, около 2.8 В (microSD нужно не меньше 2.7 В), как в старом проекте. */
#ifndef PURRGO_SUPPLY_PVD_LEVEL
#define PURRGO_SUPPLY_PVD_LEVEL PWR_PVDLEVEL_5
#endif

/* Включить PVD. Один раз при старте, до первого обращения к SD. */
void purrgo_power_port_init(void);

/*
 * Через сколько мс нужен следующий тик ядра из-за питания: пока VDD низкое, а запись ещё не заблокирована, ядро ждёт
 * подтверждения PURRGO_SUPPLY_LOW_CONFIRM_MS. UINT32_MAX - особых сроков нет.
 */
uint32_t purrgo_power_port_next_ms(void);

#endif /* PURRGO_POWER_PORT_H */
