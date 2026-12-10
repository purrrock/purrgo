/*
 * Измерение напряжения батарей (шаг 3.6): ADC1_IN16 (PB1, V_MAIN_BAT) с опорой по VREFINT.
 *
 * АЦП включается только на время измерения: purrgo_battery_measure() делает HAL_ADC_Init (через генерируемый
 * HAL_ADC_MspInit: тактирование ADC12, мультиплексор ADC/DAC = HCLK, PB1 в analog), калибровку, измерения и
 * HAL_ADC_DeInit. Между вызовами АЦП тока не потребляет. Тактирование АЦП - HCLK = 4 МГц от MSIS, HSI не нужен
 * (правило 7 в Plan.md).
 *
 * Вызывать нельзя из прерываний: опрос блокирующий и опирается на HAL_GetTick().
 */
#ifndef PURRGO_BATTERY_H
#define PURRGO_BATTERY_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Делитель на PB1 и поправка: те же значения, что в старом проекте (include/purrgo/power_config.h), фактические
 * сопротивления резисторов и CAL по сверке с мультиметром:
 *   U_блока = U_PB1 * (R_TOP + R_BOTTOM) / R_BOTTOM * CAL / 1000
 * Уточняется на шаге 3.8: CAL = CAL_текущий * U_мультиметр / U_лога.
 */
#ifndef PURRGO_BATT_DIV_R_TOP_OHM
#define PURRGO_BATT_DIV_R_TOP_OHM     1004000U
#endif
#ifndef PURRGO_BATT_DIV_R_BOTTOM_OHM
#define PURRGO_BATT_DIV_R_BOTTOM_OHM  997000U
#endif
#ifndef PURRGO_BATT_CAL_PERMILLE
#define PURRGO_BATT_CAL_PERMILLE      1004U
#endif

typedef struct
{
  uint16_t vrefint_raw;   /* среднее по VREFINT, отсчёты 14 бит */
  uint16_t pin_raw;       /* среднее по PB1, отсчёты 14 бит */
  uint16_t vdda_mv;       /* VDDA по VREFINT и заводской калибровке, мВ */
  uint16_t pin_mv;        /* напряжение на PB1, мВ */
  uint16_t pack_mv;       /* напряжение батарей (по делителю и CAL), мВ */
} purrgo_battery_t;

/*
 * Одно измерение. true - out заполнен. false - сбой (инициализация, калибровка, преобразование или VDDA вне
 * 2000..3600 мВ), out не определён. После вызова АЦП в любом случае выключен (HAL_ADC_DeInit).
 */
bool purrgo_battery_measure(purrgo_battery_t *out);

#endif /* PURRGO_BATTERY_H */
