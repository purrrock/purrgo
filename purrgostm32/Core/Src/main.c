/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Main program body
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"
#include "adc.h"
#include "icache.h"
#include "usart.h"
#include "gpio.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include "adc.h"
#include "battery.h"
#include "log.h"
#include "timebase.h"
/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
/*
 * Этап 1: поиск виновника по частям без перегенерации CubeMX. Маска групп выводов, которые сразу после
 * MX_GPIO_Init() переводятся в analog (по умолчанию 0 - все выводы остаются как настроил CubeMX):
 *   1  SD:    PB13 (SCK), PB15 (MOSI)
 *   2  HAT:   PB7 (CS), PB8 (DC), PB9 (RST), PA5 (SCK), PA7 (MOSI)
 *   4  зуммер: PA6, PB6
 *   8  PA8 (PWR_SRC, EXTI8)
 * Сборка: cmake --preset Release -DCMAKE_C_FLAGS=-DPURRGO_STAGE1_ANALOG=2
 */
#ifndef PURRGO_STAGE1_ANALOG
#define PURRGO_STAGE1_ANALOG 0
#endif

/*
 * Этап 2: период пробуждения по будильнику LPTIM1, мс (0 - будильника нет, МК спит до кнопки или PWR_SRC;
 * LPTIM1 при этом всё равно идёт на LSI). Максимум PURRGO_TIMEBASE_WAKE_MAX_MS.
 * Сборка: cmake --preset Release -DCMAKE_C_FLAGS=-DPURRGO_STAGE2_WAKE_MS=1000
 */
#ifndef PURRGO_STAGE2_WAKE_MS
#define PURRGO_STAGE2_WAKE_MS 0
#endif
/*
 * Этап 3: период измерения батареи с выводом в лог, секунды (0 - только одно измерение при старте).
 * Между измерениями МК спит в Stop 2: будильник LPTIM1 ставится на момент следующего измерения.
 * Сборка: cmake --preset Release -DCMAKE_C_FLAGS=-DPURRGO_STAGE3_BATT_PERIOD_S=60
 */
#ifndef PURRGO_STAGE3_BATT_PERIOD_S
#define PURRGO_STAGE3_BATT_PERIOD_S 0
#endif

/*
 * Этап 3, поиск лишних 0.16 мА (по частям, сборка с -DPURRGO_STAGE3_NO_BATT=1 и/или -DPURRGO_STAGE3_NO_LOG=1):
 *   NO_BATT - измерения батареи не делаются (АЦП после старта не включается);
 *   NO_LOG  - в UART ничего не выводится (USART1 после старта не включается).
 * При обоих флагах остаются только генерируемые MX_ADC1_Init()/MX_USART1_UART_Init(), снятие и возврат изоляции VDDA.
 */
#ifndef PURRGO_STAGE3_NO_BATT
#define PURRGO_STAGE3_NO_BATT 0
#endif
#ifndef PURRGO_STAGE3_NO_LOG
#define PURRGO_STAGE3_NO_LOG 0
#endif
#if PURRGO_STAGE3_NO_LOG
#define purrgo_log(...) ((void)0)
#endif

/*
 * Этап 3, поиск лишних 0.16 мА: состояние вывода PB5 (GNSS_PWR, EN ключа MT9700-N) после MX_GPIO_Init().
 *   0 - как настроил CubeMX (Output PP, Low: ключ выключен);
 *   1 - Analog (Hi-Z, как в прошивке этапа 2, где PB5 не настраивался);
 *   2 - Output PP, High (ключ включён).
 * Сборка: cmake --preset Release -DCMAKE_C_FLAGS=-DPURRGO_STAGE3_GNSS_PWR=1
 */
#ifndef PURRGO_STAGE3_GNSS_PWR
#define PURRGO_STAGE3_GNSS_PWR 0
#endif

/* Диагностика: каждое N-е пробуждение по будильнику - вспышка светодиода 20 мс (0 - выключено). */
#ifndef PURRGO_STAGE2_LED_EVERY
#define PURRGO_STAGE2_LED_EVERY 10
#endif
#if (PURRGO_STAGE2_WAKE_MS) > 32767
#error "PURRGO_STAGE2_WAKE_MS must be 0..32767"
#endif
/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/

/* USER CODE BEGIN PV */
/* Число нажатий кнопок (спад на K1..K4), накопленных обработчиком EXTI. */
static volatile uint32_t s_key_presses;
/* Пин последнего нажатия кнопки (для лога). */
static volatile uint16_t s_key_pin;
/* Срок следующего измерения батареи, мс HAL_GetTick(). */
static uint32_t s_batt_due;
/* Число изменений уровня на PWR_SRC (PA8, ST модуля ORing): любой фронт. */
static volatile uint32_t s_src_events;
/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
/* USER CODE BEGIN PFP */

/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */

/* Alive_LED на PC13 включается низким уровнем. */
static void alive_led_blink(uint32_t ms)
{
  HAL_GPIO_WritePin(Alive_LED_GPIO_Port, Alive_LED_Pin, GPIO_PIN_RESET);
  HAL_Delay(ms);
  HAL_GPIO_WritePin(Alive_LED_GPIO_Port, Alive_LED_Pin, GPIO_PIN_SET);
}

/* Нажатие кнопки (кнопки замыкают вход на GND, подтяжка вверх). Отпускание
 * (Rising) кнопок игнорируется: оно тоже будит МК, но светодиодом не отмечается. */
void HAL_GPIO_EXTI_Falling_Callback(uint16_t GPIO_Pin)
{
  if (GPIO_Pin == PWR_SRC_Pin)
  {
    s_src_events++;
  }
  else
  {
    s_key_pin = GPIO_Pin;
    s_key_presses++;
  }
}

void HAL_GPIO_EXTI_Rising_Callback(uint16_t GPIO_Pin)
{
  if (GPIO_Pin == PWR_SRC_Pin)
  {
    s_src_events++;
  }
}

#if !PURRGO_STAGE3_NO_LOG
/* Состояние тактирования, питания и портов перед сном: значения читаются до вывода, затем идёт вывод в лог. */
static void diag_dump(void)
{
  const uint32_t rcc_cr = RCC->CR, ahb1 = RCC->AHB1ENR, ahb2a = RCC->AHB2ENR1, ahb2b = RCC->AHB2ENR2;
  const uint32_t ahb3 = RCC->AHB3ENR, apb1a = RCC->APB1ENR1, apb1b = RCC->APB1ENR2, apb2 = RCC->APB2ENR;
  const uint32_t apb3 = RCC->APB3ENR, cc1 = RCC->CCIPR1, cc2 = RCC->CCIPR2, cc3 = RCC->CCIPR3;
  const uint32_t svmcr = PWR->SVMCR, ma = GPIOA->MODER, mb = GPIOB->MODER, mc = GPIOC->MODER;

  purrgo_log("DUMP RCC_CR=%08lX AHB1=%08lX AHB2_1=%08lX AHB2_2=%08lX AHB3=%08lX", (unsigned long)rcc_cr,
             (unsigned long)ahb1, (unsigned long)ahb2a, (unsigned long)ahb2b, (unsigned long)ahb3);
  purrgo_log("DUMP APB1_1=%08lX APB1_2=%08lX APB2=%08lX APB3=%08lX", (unsigned long)apb1a, (unsigned long)apb1b,
             (unsigned long)apb2, (unsigned long)apb3);
  purrgo_log("DUMP CCIPR1=%08lX CCIPR2=%08lX CCIPR3=%08lX SVMCR=%08lX", (unsigned long)cc1, (unsigned long)cc2,
             (unsigned long)cc3, (unsigned long)svmcr);
  purrgo_log("DUMP MODER A=%08lX B=%08lX C=%08lX", (unsigned long)ma, (unsigned long)mb, (unsigned long)mc);
}

#endif /* !PURRGO_STAGE3_NO_LOG */

#if !PURRGO_STAGE3_NO_LOG
/* Расширенный дамп: питание, прерывания, отладка, LPTIM1. Печатается после старта и после каждого периодического
 * измерения, чтобы сравнить состояние до и после первого измерения в цикле. */
static void diag_dump2(const char *tag)
{
  const uint32_t cr1 = PWR->CR1, cr2 = PWR->CR2, cr3 = PWR->CR3, vosr = PWR->VOSR, svmsr = PWR->SVMSR, sr = PWR->SR;
  const uint32_t imr = EXTI->IMR1, rpr = EXTI->RPR1, fpr = EXTI->FPR1, ispr0 = NVIC->ISPR[0], ispr1 = NVIC->ISPR[1];
  const uint32_t lpisr = LPTIM1->ISR, lpdier = LPTIM1->DIER, lpcr = LPTIM1->CR, dbg = DBGMCU->CR;

  purrgo_log("DUMP2[%s] PWR CR1=%08lX CR2=%08lX CR3=%08lX VOSR=%08lX SVMSR=%08lX SR=%08lX", tag, (unsigned long)cr1,
             (unsigned long)cr2, (unsigned long)cr3, (unsigned long)vosr, (unsigned long)svmsr, (unsigned long)sr);
  purrgo_log("DUMP2[%s] EXTI IMR1=%08lX RPR1=%08lX FPR1=%08lX NVIC ISPR0=%08lX ISPR1=%08lX", tag, (unsigned long)imr,
             (unsigned long)rpr, (unsigned long)fpr, (unsigned long)ispr0, (unsigned long)ispr1);
  purrgo_log("DUMP2[%s] LPTIM1 ISR=%08lX DIER=%08lX CR=%08lX DBGMCU_CR=%08lX", tag, (unsigned long)lpisr,
             (unsigned long)lpdier, (unsigned long)lpcr, (unsigned long)dbg);
}

#endif /* !PURRGO_STAGE3_NO_LOG */

/* Одно измерение батареи с выводом результата в лог. */
static void battery_report(void)
{
#if PURRGO_STAGE3_NO_BATT
  return;
#endif
  purrgo_battery_sample_t b;

  if (purrgo_battery_measure(&b))
  {
    purrgo_log("BATT: vdda=%u mV pin=%u mV pack=%u mV (raw vref=%u bat=%u)", (unsigned)b.vdda_mv,
               (unsigned)b.pin_mv, (unsigned)b.pack_mv, (unsigned)b.vref_raw, (unsigned)b.bat_raw);
  }
  else
  {
    purrgo_log("BATT: measurement failed");
  }
}

#if !PURRGO_STAGE3_NO_LOG
static const char *key_name(uint16_t pin)
{
  switch (pin)
  {
    case K1_Pin: return "K1";
    case K2_Pin: return "K2";
    case K3_Pin: return "K3";
    case K4_Pin: return "K4";
    default:     return "K?";
  }
}

#endif /* !PURRGO_STAGE3_NO_LOG */

#if PURRGO_STAGE1_ANALOG != 0
/* HAL_GPIO_Init(analog) линию EXTI не гасит, а переход "вход -> analog" выглядит как спад: гасим сами. */
static void pins_analog(GPIO_TypeDef *port, uint16_t pins)
{
  GPIO_InitTypeDef g = {0};

  for (uint32_t line = 0U; line < 16U; line++)
  {
    if ((pins & (1UL << line)) == 0U)
    {
      continue;
    }
    const uint32_t sel = (EXTI->EXTICR[line >> 2U] >> ((line & 3U) * 8U)) & 0xFFU;
    if (sel == GPIO_GET_INDEX(port))
    {
      EXTI->IMR1  &= ~(1UL << line);
      EXTI->RTSR1 &= ~(1UL << line);
      EXTI->FTSR1 &= ~(1UL << line);
      EXTI->RPR1   =  (1UL << line);
      EXTI->FPR1   =  (1UL << line);
    }
  }
  g.Pin = pins;
  g.Mode = GPIO_MODE_ANALOG;
  g.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(port, &g);
}

static void stage1_release(void)
{
#if (PURRGO_STAGE1_ANALOG) & 1
  pins_analog(GPIOB, GPIO_PIN_13 | GPIO_PIN_15);
#endif
#if (PURRGO_STAGE1_ANALOG) & 2
  pins_analog(GPIOB, GPIO_PIN_7 | GPIO_PIN_8 | GPIO_PIN_9);
  pins_analog(GPIOA, GPIO_PIN_5 | GPIO_PIN_7);
#endif
#if (PURRGO_STAGE1_ANALOG) & 4
  pins_analog(GPIOA, GPIO_PIN_6);
  pins_analog(GPIOB, GPIO_PIN_6);
#endif
#if (PURRGO_STAGE1_ANALOG) & 8
  pins_analog(PWR_SRC_GPIO_Port, PWR_SRC_Pin);
#endif
}
#endif

/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{

  /* USER CODE BEGIN 1 */

  /* USER CODE END 1 */

  /* MCU Configuration--------------------------------------------------------*/

  /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
  HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* USER CODE BEGIN SysInit */
  /* Генерируемые ниже MX_ADC1_Init() и MX_USART1_UART_Init() запускаются при старте: для АЦП нужно снять изоляцию VDDA
   * (после теста ниже изоляция возвращается). */
  __HAL_RCC_PWR_CLK_ENABLE();
  HAL_PWREx_EnableVddA();
  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_ICACHE_Init();
  MX_USART1_UART_Init();
  MX_ADC1_Init();
  /* USER CODE BEGIN 2 */
  /* Таймбаза на LPTIM1 не запустилась (LSI или LPTIM1): светодиод горит постоянно, дальше не идём. */
  if (!purrgo_timebase_ready())
  {
    HAL_GPIO_WritePin(Alive_LED_GPIO_Port, Alive_LED_Pin, GPIO_PIN_RESET);
    Error_Handler();
  }
#if PURRGO_STAGE1_ANALOG != 0
  stage1_release();
#endif
#if PURRGO_STAGE3_GNSS_PWR == 1
  {
    GPIO_InitTypeDef g = {0};

    g.Pin = GNSS_PWR_Pin;
    g.Mode = GPIO_MODE_ANALOG;
    g.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(GNSS_PWR_GPIO_Port, &g);
  }
#elif PURRGO_STAGE3_GNSS_PWR == 2
  HAL_GPIO_WritePin(GNSS_PWR_GPIO_Port, GNSS_PWR_Pin, GPIO_PIN_SET);
#endif
  /* USART1 и АЦП после генерируемой инициализации выключаем сразу: между сообщениями лога и измерениями батареи они
   * обесточены (purrgo_log() и purrgo_battery_measure() включают их сами). */
  purrgo_log_init();
  (void)HAL_ADC_DeInit(&hadc1);
  HAL_PWREx_DisableVddA();
  /* CubeMX включает HSI16 в SystemClock_Config() (он нужен АЦП как тактовый сигнал), а выключенным в Stop 2 он не
   * становится: около 0.16 мА. Дальше HSI включает и выключает только purrgo_battery_measure(). */
  __HAL_RCC_HSI_DISABLE();

  /* Один длинный всплеск светодиода при старте (признак перезапуска). */
  alive_led_blink(300);

  purrgo_log("PurrGO stage 3: boot, RCC_CSR=0x%08lX", (unsigned long)RCC->CSR);
  __HAL_RCC_CLEAR_RESET_FLAGS();
  battery_report();
#if !PURRGO_STAGE3_NO_LOG
  diag_dump();
  diag_dump2("boot");
#endif
  s_batt_due = HAL_GetTick() + (uint32_t)PURRGO_STAGE3_BATT_PERIOD_S * 1000U;
  /* USER CODE END 2 */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
  while (1)
  {
    /* USER CODE END WHILE */

    /* USER CODE BEGIN 3 */
    /* Всё время в Stop 2. Будят кнопки K1..K4 и смена уровня на PWR_SRC (EXTI):
     * нажатие кнопки - одна вспышка светодиода, смена источника питания - две, затем снова сон.
     * После пробуждения тактирование не меняется: Stop 2 возвращается
     * на MSIS 4 МГц, как и настроено в SystemClock_Config(). */
    if (s_key_presses != 0U)
    {
      s_key_presses = 0U;
      alive_led_blink(50);
      purrgo_log("KEY: %s", key_name(s_key_pin));
    }
    if (s_src_events != 0U)
    {
      s_src_events = 0U;
      alive_led_blink(50);
      HAL_Delay(100);
      alive_led_blink(50);
      purrgo_log("PWR_SRC: %s", (HAL_GPIO_ReadPin(PWR_SRC_GPIO_Port, PWR_SRC_Pin) == GPIO_PIN_SET) ? "high" : "low");
    }
#if PURRGO_STAGE3_BATT_PERIOD_S != 0
    if ((int32_t)(HAL_GetTick() - s_batt_due) >= 0)
    {
      battery_report();
#if !PURRGO_STAGE3_NO_LOG
      diag_dump();
      diag_dump2("loop");
#endif
      s_batt_due = HAL_GetTick() + (uint32_t)PURRGO_STAGE3_BATT_PERIOD_S * 1000U;
    }
#endif
#if (PURRGO_STAGE2_WAKE_MS != 0) && (PURRGO_STAGE2_LED_EVERY != 0)
    {
      static uint32_t s_irq_seen;
      const uint32_t irq = purrgo_timebase_irq_count();

      if (irq != s_irq_seen)
      {
        s_irq_seen = irq;
        if ((irq % PURRGO_STAGE2_LED_EVERY) == 0U)
        {
          alive_led_blink(20);
        }
      }
    }
#endif

    /* При PRIMASK=1 ожидающее прерывание всё равно выводит из WFI, а флаг
     * проверяется без окна гонки между проверкой и входом в сон. */
    __disable_irq();
    if ((s_key_presses == 0U) && (s_src_events == 0U))
    {
      uint32_t wake_ms = PURRGO_STAGE2_WAKE_MS;   /* 0 - без будильника */
#if PURRGO_STAGE3_BATT_PERIOD_S != 0
      {
        int32_t left = (int32_t)(s_batt_due - HAL_GetTick());   /* до следующего измерения батареи, мс */

        if (left < 1)
        {
          left = 1;
        }
        if ((uint32_t)left > PURRGO_TIMEBASE_WAKE_MAX_MS)
        {
          left = (int32_t)PURRGO_TIMEBASE_WAKE_MAX_MS;   /* дальше - несколько пробуждений подряд */
        }
        if ((wake_ms == 0U) || ((uint32_t)left < wake_ms))
        {
          wake_ms = (uint32_t)left;
        }
      }
#endif
      if (wake_ms != 0U)
      {
        /* false - будильник не поставлен: спать нельзя, пройти цикл ещё раз. */
        if (purrgo_timebase_wake_arm(wake_ms))
        {
          HAL_PWREx_EnterSTOP2Mode(PWR_STOPENTRY_WFI);
        }
        purrgo_timebase_wake_disarm();
      }
      else
      {
        HAL_PWREx_EnterSTOP2Mode(PWR_STOPENTRY_WFI);
      }
    }
    __enable_irq();
  }
  /* USER CODE END 3 */
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Configure the main internal regulator output voltage
  */
  if (HAL_PWREx_ControlVoltageScaling(PWR_REGULATOR_VOLTAGE_SCALE4) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSI|RCC_OSCILLATORTYPE_MSI;
  RCC_OscInitStruct.HSIState = RCC_HSI_ON;
  RCC_OscInitStruct.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
  RCC_OscInitStruct.MSIState = RCC_MSI_ON;
  RCC_OscInitStruct.MSICalibrationValue = RCC_MSICALIBRATION_DEFAULT;
  RCC_OscInitStruct.MSIClockRange = RCC_MSIRANGE_4;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_NONE;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2
                              |RCC_CLOCKTYPE_PCLK3;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_MSI;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV1;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;
  RCC_ClkInitStruct.APB3CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_0) != HAL_OK)
  {
    Error_Handler();
  }
}

/* USER CODE BEGIN 4 */

/* USER CODE END 4 */

/**
  * @brief  This function is executed in case of error occurrence.
  * @param None
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  /* User can add his own implementation to report the HAL error return state */
  __disable_irq();
  while (1)
  {
  }
  /* USER CODE END Error_Handler_Debug */
}
#ifdef USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
