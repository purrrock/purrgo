/*
 * Измерение напряжения батареи на ADC1_IN16. См. battery.h.
 */
#include "battery.h"

#include "adc.h"
#include "main.h"

#define BATT_SAMPLES       16U
#define BATT_POLL_TIMEOUT  10U      /* мс на одно преобразование */

/* Допустимый диапазон VDDA, мВ: вне него VREFINT считается неисправным. */
#define BATT_VDDA_MIN_MV   2000U
#define BATT_VDDA_MAX_MV   3600U
#define BATT_FULL_SCALE    16383U   /* 14 бит */

/* Среднее BATT_SAMPLES преобразований канала channel (АЦП уже включён и откалиброван). */
static bool adc_read_average(uint32_t channel, uint32_t *out_avg)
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
        *out_avg = sum / BATT_SAMPLES;
    }
    return ok;
}

/* Включить HSI16 и дождаться готовности (несколько мкс; по таймауту 5 мс АЦП всё равно запускается). */
static void hsi_on(void)
{
    const uint32_t t0 = HAL_GetTick();

    __HAL_RCC_HSI_ENABLE();
    while ((READ_BIT(RCC->CR, RCC_CR_HSIRDY) == 0U) && ((HAL_GetTick() - t0) < 5U))
    {
    }
}

bool purrgo_battery_measure(purrgo_battery_sample_t *out)
{
    uint32_t vref_raw = 0U;
    uint32_t bat_raw = 0U;
    bool ok = false;

    __HAL_RCC_PWR_CLK_ENABLE();
    HAL_PWREx_EnableVddA();          /* снять изоляцию VDDA: без неё аналоговые блоки не работают */
    hsi_on();                        /* тактовый сигнал АЦП (ADCDACSEL = HSI16), в Stop 2 HSI должен быть выключен */
    MX_ADC1_Init();                  /* HAL_ADC_Init: регулятор АЦП, тактирование ADC12, PB1 в analog */

    if (HAL_ADCEx_Calibration_Start(&hadc1, ADC_CALIB_OFFSET_LINEARITY, ADC_SINGLE_ENDED) == HAL_OK)
    {
        ok = adc_read_average(ADC_CHANNEL_VREFINT, &vref_raw) && (vref_raw != 0U) &&
             adc_read_average(ADC_CHANNEL_16, &bat_raw);
    }

    (void)HAL_ADC_DeInit(&hadc1);    /* регулятор АЦП и тактирование ADC12 выключены */
    __HAL_RCC_HSI_DISABLE();
    HAL_PWREx_DisableVddA();

    if (!ok)
    {
        return false;
    }

    /* Реальное VDDA по VREFINT и заводской калибровке (VREFINT_CAL при 3,0 В). */
    const uint32_t vdda_mv = __HAL_ADC_CALC_VREFANALOG_VOLTAGE(hadc1.Instance, vref_raw, ADC_RESOLUTION_14B);

    if ((vdda_mv < BATT_VDDA_MIN_MV) || (vdda_mv > BATT_VDDA_MAX_MV))
    {
        return false;
    }

    const uint32_t pin_mv = (bat_raw * vdda_mv + (BATT_FULL_SCALE / 2U)) / BATT_FULL_SCALE;

    out->vdda_mv = (uint16_t)vdda_mv;
    out->pin_mv = (uint16_t)pin_mv;
    out->pack_mv = (uint16_t)(pin_mv * PURRGO_BATT_DIVIDER);
    out->vref_raw = (uint16_t)vref_raw;
    out->bat_raw = (uint16_t)bat_raw;
    return true;
}
