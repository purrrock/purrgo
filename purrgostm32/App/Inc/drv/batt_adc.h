/*
 * Измерение напряжения батарей (шаг 3.6): ADC1_IN16 (PB1, V_MAIN_BAT) с опорой по VREFINT.
 *
 * АЦП включается только на время измерения: purrgo_batt_adc_measure() делает HAL_ADC_Init (через генерируемый
 * HAL_ADC_MspInit: тактирование ADC12, мультиплексор ADC/DAC = HCLK, PB1 в analog), калибровку, измерения и
 * HAL_ADC_DeInit. Между вызовами АЦП тока не потребляет. Тактирование АЦП - HCLK = 4 МГц от MSIS, HSI не нужен
 * (правило 3 в docs/power.md, п. 6).
 *
 * Вызывать нельзя из прерываний: опрос блокирующий и опирается на HAL_GetTick().
 */
#ifndef PURRGO_BATT_ADC_H
#define PURRGO_BATT_ADC_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Делитель на PB1 и поправка - общие с ядром: PURRGO_HW_BATT_* в include/purrgo/power_config.h.
 * Уточнение: CAL = CAL_текущий * U_мультиметр / U_лога.
 */

typedef struct
{
  uint16_t vrefint_raw;   /* среднее по VREFINT, отсчёты 14 бит */
  uint16_t pin_raw;       /* среднее по PB1, отсчёты 14 бит */
  uint16_t vdda_mv;       /* VDDA по VREFINT и заводской калибровке, мВ */
  uint16_t pin_mv;        /* напряжение на PB1, мВ */
  uint16_t pack_mv;       /* напряжение батарей (по делителю и CAL), мВ */
} purrgo_batt_sample_t;

/*
 * Одно измерение. true - out заполнен. false - сбой (инициализация, калибровка, преобразование или VDDA вне
 * 2000..3600 мВ), out не определён. После вызова АЦП в любом случае выключен (HAL_ADC_DeInit).
 */
bool purrgo_batt_adc_measure(purrgo_batt_sample_t *out);

#endif /* PURRGO_BATT_ADC_H */
