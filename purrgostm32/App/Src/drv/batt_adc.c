/*
 * Измерение напряжения батарей. См. batt_adc.h.
 *
 * Опорой АЦП служит VDDA (3.3 В, неточная), поэтому сначала измеряется внутренний канал VREFINT и по заводской
 * калибровке вычисляется реальное VDDA, затем канал PB1. На каждый канал BATT_SAMPLES преобразований, берётся
 * среднее. Время выборки максимальное: источник - делитель на мегаомных резисторах (скорость не важна).
 */
#include "batt_adc.h"

#include "purrgo/hardware_config.h"

#include "adc.h"
#include "clock.h"
#include "main.h"

#define BATT_SAMPLES       16U
#define BATT_POLL_TIMEOUT  10U      /* мс на одно преобразование (814 тактов при 4 МГц - около 0.2 мс) */
#define BATT_FULL_SCALE    16383U   /* 14 бит */

/* Допустимый диапазон VDDA, мВ: вне него VREFINT считается неисправным. */
#define BATT_VDDA_MIN_MV   2000U
#define BATT_VDDA_MAX_MV   3600U

/* Среднее BATT_SAMPLES преобразований канала channel; false при ошибке. */
static bool adc_read_average(uint32_t channel, uint16_t *out_avg)
{
  ADC_ChannelConfTypeDef cfg = {0};

  cfg.Channel      = channel;
  cfg.Rank         = ADC_REGULAR_RANK_1;
  cfg.SamplingTime = ADC_SAMPLETIME_814CYCLES;
  cfg.SingleDiff   = ADC_SINGLE_ENDED;
  cfg.OffsetNumber = ADC_OFFSET_NONE;
  cfg.Offset       = 0;

  if (HAL_ADC_ConfigChannel(&hadc1, &cfg) != HAL_OK)
  {
    return false;
  }

  uint32_t sum = 0U;
  bool ok = true;

  for (uint32_t i = 0U; i < BATT_SAMPLES; i++)
  {
    if ((HAL_ADC_Start(&hadc1) != HAL_OK) || (HAL_ADC_PollForConversion(&hadc1, BATT_POLL_TIMEOUT) != HAL_OK))
    {
      ok = false;
      break;
    }
    sum += HAL_ADC_GetValue(&hadc1);
  }
  (void)HAL_ADC_Stop(&hadc1);

  if (ok)
  {
    *out_avg = (uint16_t)(sum / BATT_SAMPLES);
  }
  return ok;
}

/* Измерения при включённом и откалиброванном АЦП. */
static bool measure_adc_on(purrgo_batt_sample_t *out)
{
  if (!adc_read_average(ADC_CHANNEL_VREFINT, &out->vrefint_raw) || (out->vrefint_raw == 0U) ||
      !adc_read_average(ADC_CHANNEL_16, &out->pin_raw))
  {
    return false;
  }

  /* Реальное VDDA по VREFINT и заводской калибровке (VREFINT_CAL при 3.0 В). */
  const uint32_t vdda_mv = __HAL_ADC_CALC_VREFANALOG_VOLTAGE(hadc1.Instance, out->vrefint_raw, ADC_RESOLUTION_14B);

  if ((vdda_mv < BATT_VDDA_MIN_MV) || (vdda_mv > BATT_VDDA_MAX_MV))
  {
    return false;
  }

  const uint32_t pin_mv = ((uint32_t)out->pin_raw * vdda_mv + (BATT_FULL_SCALE / 2U)) / BATT_FULL_SCALE;

  out->vdda_mv = (uint16_t)vdda_mv;
  out->pin_mv  = (uint16_t)pin_mv;
  const uint64_t pack_mv = (uint64_t)pin_mv * (PURRGO_HW_BATT_DIV_R_TOP_OHM + PURRGO_HW_BATT_DIV_R_BOTTOM_OHM) /
                           PURRGO_HW_BATT_DIV_R_BOTTOM_OHM * PURRGO_HW_BATT_CAL_PERMILLE / 1000U;
  out->pack_mv = (uint16_t)pack_mv;
  return true;
}

bool purrgo_batt_adc_measure(purrgo_batt_sample_t *out)
{
  bool ok = false;

  /* Шаг 8.3: на 80 МГц блок читается на 50-100 мВ ниже, чем на 4 МГц, поэтому измеряем всегда в режиме slow. */
  const bool was_fast = purrgo_clock_is_fast();

  if (was_fast)
  {
    purrgo_clock_slow();
  }

  /* После HAL_ADC_DeInit() состояние хендла RESET: HAL_ADC_Init() вызовет HAL_ADC_MspInit() (тактирование, PB1). */
  if (HAL_ADC_Init(&hadc1) == HAL_OK)
  {
    /* В deep power-down калибровка теряется, поэтому калибруем при каждом включении. */
    if (HAL_ADCEx_Calibration_Start(&hadc1, ADC_CALIB_OFFSET_LINEARITY, ADC_SINGLE_ENDED) == HAL_OK)
    {
      ok = measure_adc_on(out);
    }
  }

  (void)HAL_ADC_DeInit(&hadc1);
  if (was_fast)
  {
    (void)purrgo_clock_fast();   /* при неудаче остаёмся в slow, причина уже в логе */
  }
  return ok;
}
