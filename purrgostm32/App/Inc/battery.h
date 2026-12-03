/*
 * Измерение напряжения батареи: ADC1_IN16 (PB1, V_MAIN_BAT) через делитель 1 МОм + 1 МОм и конденсатор 100 нФ.
 *
 * Опорой АЦП служит VDDA (3,3 В от TPS63802), оно неточное, поэтому перед измерением батареи измеряется внутренний
 * канал VREFINT и по заводской калибровке вычисляется реальное VDDA. На каждый канал берётся BATT_SAMPLES
 * преобразований, результат - среднее, время выборки максимальное (источник - мегаомный делитель).
 *
 * Между измерениями АЦП полностью обесточен: HAL_ADC_DeInit() выключает регулятор АЦП и тактирование ADC12,
 * изоляция VDDA включается снова (HAL_PWREx_DisableVddA). Каждое измерение заново включает и калибрует АЦП.
 */
#ifndef PURRGO_BATTERY_H
#define PURRGO_BATTERY_H

#include <stdbool.h>
#include <stdint.h>

/* Делитель V_MAIN_BAT: 1 МОм + 1 МОм, напряжение на выводе PB1 вдвое меньше напряжения батарей. */
#define PURRGO_BATT_DIVIDER 2U

typedef struct
{
    uint16_t vdda_mv;     /* VDDA по VREFINT, мВ */
    uint16_t pin_mv;      /* напряжение на PB1, мВ */
    uint16_t pack_mv;     /* напряжение батарей (pin_mv * делитель), мВ */
    uint16_t vref_raw;    /* среднее по каналу VREFINT, отсчёты (14 бит) */
    uint16_t bat_raw;     /* среднее по каналу IN16, отсчёты (14 бит) */
} purrgo_battery_sample_t;

/* Одно измерение. false - сбой (калибровка, преобразование или VDDA вне 2.0-3.6 В), out не заполняется. */
bool purrgo_battery_measure(purrgo_battery_sample_t *out);

#endif /* PURRGO_BATTERY_H */
