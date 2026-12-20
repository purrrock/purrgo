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
#include "lpdma.h"
#include "usart.h"
#include "spi.h"
#include "gpio.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include "app_main.h"
#include "purrgo/app_fsm.h"
#include "batt_adc.h"
#include "buttons.h"
#include "buzzer.h"
#include "clock.h"
#include "gnss_power.h"
#include "log.h"
#include "loadmon.h"
#include "sd_drv.h"
#include "hat_power.h"
#include "gnss_port.h"
#include "display_port.h"
#include "eink.h"
#include "timebase.h"
#include "fs_port.h"
#include "logger_port.h"
#include "purrgo/logger.h"
#include "purrgo/system_time.h"
#include "reset_guard.h"
#include "watchdog.h"
#include "power_port.h"
#include "sound_port.h"
#include "swd_gate.h"
/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
/* Будильник не длиннее этого (мс): между вызовами HAL_GetTick() должно проходить меньше 60 с (timebase.h). */
#define PURRGO_WAKE_CAP_MS 30000U
#if PURRGO_IWDG_ENABLED
/* IWDG считает и в Stop 2 - будить МК не реже половины его таймаута (watchdog.h). */
#if (PURRGO_WAKE_CAP_MS) > ((PURRGO_IWDG_TIMEOUT_S) * 500U)
#undef PURRGO_WAKE_CAP_MS
#define PURRGO_WAKE_CAP_MS ((PURRGO_IWDG_TIMEOUT_S) * 500U)
#endif
#endif
/* Опрос BUSY панели без EXTI: пока задание ждёт спада BUSY, МК просыпается не реже этого срока, мс. */
#define PURRGO_EINK_BUSY_POLL_MS 100U
/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/

/* USER CODE BEGIN PV */
/* Число изменений уровня на PWR_SRC (PA8, ST модуля ORing): любой фронт. */
static volatile uint32_t s_src_events;
/* Сколько мс МК может спать, пока дисплею ничего не нужно от главного цикла (purrgo_eink_wait_ms()). */
static uint32_t s_eink_ms = PURRGO_EINK_WAIT_FOREVER;
#if PURRGO_WAKE_DIAG
/* Диагностика сна (watchdog.h, PURRGO_WAKE_DIAG): длительность последнего Stop 2, поставленный будильник, максимум. */
static volatile bool s_diag_pending;
static uint32_t s_diag_slept_ms;
static uint32_t s_diag_alarm_ms;
static uint32_t s_diag_max_ms;
#endif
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

/* Шаг 9.1.9: фронты кнопок (оба: нажатие и отпускание) уходят в драйвер кнопок с меткой времени (buttons.h), смена
 * уровня PWR_SRC считается здесь. */
void HAL_GPIO_EXTI_Falling_Callback(uint16_t GPIO_Pin)
{
  if (GPIO_Pin == PWR_SRC_Pin)
  {
    s_src_events++;
  }
  else
  {
    (void)purrgo_buttons_edge_isr(GPIO_Pin);
  }
}

void HAL_GPIO_EXTI_Rising_Callback(uint16_t GPIO_Pin)
{
  if (GPIO_Pin == PWR_SRC_Pin)
  {
    s_src_events++;
  }
  else
  {
    (void)purrgo_buttons_edge_isr(GPIO_Pin);
  }
}

/* Через сколько мс будить МК: ближайший из сроков модулей (лог, SD, дисплей, приложение, звук), 1..PURRGO_WAKE_CAP_MS. */
static uint32_t next_wake_ms(void)
{
  uint32_t ms = PURRGO_WAKE_CAP_MS;

  {
    /* Шаг 9.1.5: срок записи лога на SD (UINT32_MAX - выключена). 0 означает "уже пора": будильник минимум на 1 мс. */
    const uint32_t log_ms = purrgo_logger_sd_next_ms(HAL_GetTick());

    if (log_ms < ms)
    {
      ms = (log_ms == 0U) ? 1U : log_ms;
    }
  }
  {
    /* Шаг 9.1.6: срок выключения карты SD по простою. */
    const uint32_t sd_ms = purrgo_fs_next_ms(HAL_GetTick());

    if (sd_ms < ms)
    {
      ms = (sd_ms == 0U) ? 1U : sd_ms;
    }
  }
  {
    /* Срок, к которому драйверу дисплея нужен опрос (BUSY панели, автоотключение аналога, сон HAT). */
    uint32_t eink_ms = s_eink_ms;

    if (eink_ms != PURRGO_EINK_WAIT_FOREVER)
    {
      if (eink_ms == 0U)
      {
        eink_ms = 1U;
      }
      if (eink_ms > PURRGO_EINK_BUSY_POLL_MS)
      {
        eink_ms = PURRGO_EINK_BUSY_POLL_MS;   /* BUSY без прерывания: опрос раз в 100 мс */
      }
      if (eink_ms < ms)
      {
        ms = eink_ms;
      }
    }
  }
  {
    /* Срок приложения: кнопки (debounce, LONG), период тика ядра, кадр; UINT32_MAX - только по фронту. Будильник нужен
     * всегда: без сроков кнопок МК спал бы до фронта. */
    const uint32_t app_ms = purrgo_app_main_next_ms();

    if (app_ms < ms)
    {
      ms = (app_ms == 0U) ? 1U : app_ms;
    }
  }
  {
    /* Шаг 9.1.17: конец текущего шага сигнала. */
    const uint32_t sound_ms = purrgo_sound_port_wait_ms(HAL_GetTick());

    if (sound_ms < ms)
    {
      ms = (sound_ms == 0U) ? 1U : sound_ms;
    }
  }
  return ms;
}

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

  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_LPDMA1_Init();
  MX_ICACHE_Init();
  MX_USART1_UART_Init();
  MX_ADC1_Init();
  MX_LPUART1_UART_Init();
  MX_SPI1_Init();
  MX_SPI2_Init();
  /* USER CODE BEGIN 2 */
  /* Шаг 3.2: USART1 включён генерируемым MX_USART1_UART_Init(), лога ещё нет: сразу выключаем (тактирование USART1
   * отключено, PA9 и PA10 снова в analog). */
  (void)HAL_UART_DeInit(&huart1);
  /* Шаг 4.4: так же сразу выключаем LPUART1, включённый генерируемым MX_LPUART1_UART_Init() (тактирование отключено,
   * PA2 и PA3 снова в analog). Включается только вместе с GNSS (port/gnss_io.c). */
  (void)HAL_UART_DeInit(&hlpuart1);
  /* Шаг 7.1: так же сразу выключаем LPDMA1, включённый генерируемым MX_LPDMA1_Init() (канал 0 освобождён, прерывание
   * отключено, тактирование LPDMA1 отключено). Канал заново инициализируется вместе с GNSS (port/gnss_io.c: сначала HAL_DMAEx_List_Init() в режиме CIRCULAR и LinkQ, затем __HAL_LINKDMA). */
  (void)HAL_DMA_DeInit(&handle_LPDMA1_Channel0);
  HAL_NVIC_DisableIRQ(LPDMA1_Channel0_IRQn);
  __HAL_RCC_LPDMA1_CLK_DISABLE();
  /* Шаг 3.5: так же сразу выключаем АЦП, включённый генерируемым MX_ADC1_Init() (регулятор АЦП, тактирование ADC12,
   * PB1 снова в analog). */
  (void)HAL_ADC_DeInit(&hadc1);
  /* Шаг 5.1: так же сразу выключаем SPI2, включённый генерируемым MX_SPI2_Init() (тактирование SPI2 отключено, PB13..PB15
   * снова в analog). Включается только на время работы с картой (sd_drv.c). */
  (void)HAL_SPI_DeInit(&hspi2);
  /* Шаг 6.1: так же сразу выключаем SPI1, включённый генерируемым MX_SPI1_Init(), и усыпляем линии HAT: RST, SCK, MOSI, DC,
   * CS в Low, BUSY в analog (hat_power.c). Включается только на время работы с дисплеем (шаг 6.2). */
  purrgo_hat_sleep_lines();
  /* Шаг 9.1.19: причина сброса и счётчик аварийных перезапусков (reset_guard.h) - до проверки таймбазы: не запустившаяся
   * таймбаза тоже аварийный перезапуск. Флаги сброса RCC очищаются внутри, поэтому RCC->CSR запоминается здесь. */
  const uint32_t boot_csr = RCC->CSR;
  const bool boot_halt = purrgo_reset_guard_early(boot_csr);
  /* Таймбаза на LPTIM1 не запустилась (LSI или LPTIM1): светодиод горит постоянно, дальше не идём. */
  if (!purrgo_timebase_ready())
  {
    HAL_GPIO_WritePin(Alive_LED_GPIO_Port, Alive_LED_Pin, GPIO_PIN_RESET);
    Error_Handler();
  }
  /* Шаг 4.1: GNSS в выключенное состояние (PB0 Low, PA2/PA3 Analog, PB5 Low). После сброса это уже так (MX_GPIO_Init),
   * вызов задаёт момент снятия VCC для паузы перед следующим включением и держит правило в одном месте. */
  purrgo_gnss_pwr_off();
  /* Один длинный всплеск светодиода при старте (признак перезапуска). */
  alive_led_blink(300);

  /* Шаг 3.3: одна строка в лог при старте (причина сброса), затем флаги сброса очищаются. */
  purrgo_log("PurrGO: boot, RCC_CSR=0x%08lX", (unsigned long)boot_csr);
  purrgo_logger_init();   /* шаг 9.1.3: логгер ядра */
  purrgo_reset_guard_log();   /* шаг 9.1.19: причина сброса (IWDG, HardFault), счётчик перезапусков, останов */
  /* Шаг 4.1: контроль выключенного состояния по фактическим уровням выводов (оба должны быть 0). */
  purrgo_log("GNSS: off, GNSS_PWR=%d GNSS_EN=%d", (int)HAL_GPIO_ReadPin(GNSS_PWR_GPIO_Port, GNSS_PWR_Pin),
             (int)HAL_GPIO_ReadPin(GNSS_EN_GPIO_Port, GNSS_EN_Pin));

  /* Шаг 5.1: карта обесточена (SD_PWR = Low), линии SD в analog: контроль по фактическим режимам выводов (an/an/an/an). */
  purrgo_sd_init();
  purrgo_sd_log_pins();

  /* Шаг 6.1: линии HAT во сне: контроль по фактическим режимам выводов (RST, SCK, MOSI, DC, CS: out/0, BUSY: an, SPI1=off). */
  purrgo_hat_log_pins();

  /* Шаг 8.1: PA6 и PB6 - выходы в Low, TIM16 выключен (после сброса выводы в analog, CubeMX их не настраивает). */
  purrgo_buzzer_init();
  purrgo_sound_port_init();
  purrgo_buzzer_log_pins();

  /* Шаг 7.1: LPUART1 и LPDMA1 выключены: PA2 и PA3 в analog, тактирование выключено, источник LPUART1 = PCLK3 (CCIPR3 = 0). */
  purrgo_gnss_io_log_state();

  /* Шаг 9.1.19: слишком много аварийных перезапусков подряд - не стартовать, всё выключить и уснуть (до выключателя батарей). */
  if (boot_halt)
  {
    purrgo_reset_guard_halt();
  }

  /* Шаг 3.6: одно измерение батарей при старте (АЦП включается и полностью выключается внутри). */
  {
    purrgo_batt_sample_t batt;
    const uint32_t t0 = HAL_GetTick();

    if (purrgo_batt_adc_measure(&batt))
    {
      purrgo_log("BATT boot: vdda=%u mV vref_raw=%u pin_raw=%u pin=%u mV pack=%u mV (%lu ms)", (unsigned)batt.vdda_mv,
                 (unsigned)batt.vrefint_raw, (unsigned)batt.pin_raw, (unsigned)batt.pin_mv, (unsigned)batt.pack_mv,
                 (unsigned long)(HAL_GetTick() - t0));
    }
    else
    {
      purrgo_log("BATT boot: measurement failed");
    }
    /* Контроль правила 7: после DeInit мультиплексор ADC/DAC должен остаться HCLK (биты 14:12 = 000). */
    purrgo_log("BATT: CCIPR3=0x%08lX ADCDACSEL=%lu", (unsigned long)RCC->CCIPR3,
               (unsigned long)((RCC->CCIPR3 & RCC_CCIPR3_ADCDACSEL) >> RCC_CCIPR3_ADCDACSEL_Pos));
  }
  /* Шаг 9.1.16: PVD включается до монтирования карты (конфигурацию читает приложение). */
  purrgo_power_port_init();
  /* Шаг 9.1.10: приложение: дисплей, баннер, ядро (конфигурация с SD), кнопки. */
  purrgo_app_main_init();
  /* Шаг 8.2: IWDG запускается последним в инициализации. MX_IWDG_Init() не вызывается (CubeMX: Do Not Generate Function
   * Call), см. watchdog.h. */
  purrgo_iwdg_start();
  /* USER CODE END 2 */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
  while (1)
  {
    /* USER CODE END WHILE */

    /* USER CODE BEGIN 3 */
    purrgo_load_begin(PURRGO_LOAD_POSTWAKE);   /* loadmon.h: начало прохода после пробуждения */
    purrgo_iwdg_refresh();     /* шаг 8.2: каждое пробуждение (пусто, пока IWDG не запущен) */
#if PURRGO_WAKE_DIAG
    if (s_diag_pending)
    {
      s_diag_pending = false;
      purrgo_log("Stop2 wake: slept %lu ms, alarm %lu ms, max %lu ms", (unsigned long)s_diag_slept_ms,
                 (unsigned long)s_diag_alarm_ms, (unsigned long)s_diag_max_ms);
    }
#endif
    purrgo_fi_service(HAL_GetTick());   /* внедрение отказа для проверки защиты (watchdog.h, пусто в обычной сборке) */
    purrgo_reset_guard_service(HAL_GetTick());   /* шаг 9.1.19: после 5 минут работы счётчик перезапусков обнуляется */
    purrgo_load_service(HAL_GetTick(), (int)purrgo_app_get_state());   /* -DPURRGO_LOAD_PROFILE=1: отчёт о доле Run/Sleep/Stop 2 (loadmon.h) */
    purrgo_load_end();
    /* Всё время в Stop 2. Будят кнопки K1..K4 и смена уровня на PWR_SRC (EXTI):
     * смена источника питания - две вспышки светодиода, затем снова сон.
     * После пробуждения тактирование не меняется: Stop 2 возвращается
     * на MSIS 4 МГц, как и настроено в SystemClock_Config(). */
    purrgo_app_main_poll();     /* шаг 9.1.10: тик ядра, кнопки -> конечный автомат, перерисовка (app_main.h) */
    if (s_src_events != 0U)
    {
      __disable_irq();
      const uint32_t events = s_src_events;
      s_src_events = 0U;
      __enable_irq();

      alive_led_blink(50);
      HAL_Delay(100);
      alive_led_blink(50);
      purrgo_log("PWR_SRC: %s (events=%lu)", (HAL_GPIO_ReadPin(PWR_SRC_GPIO_Port, PWR_SRC_Pin) == GPIO_PIN_SET) ? "high" : "low",
                 (unsigned long)events);
    }
    purrgo_load_begin(PURRGO_LOAD_POSTWAKE);
    purrgo_swd_service();                      /* лог об отключённом SWD (однократно) */
    purrgo_sound_port_service(HAL_GetTick());  /* шаг 9.1.17: следующий шаг сигнала или его конец */
    purrgo_load_end();

    purrgo_load_begin(PURRGO_LOAD_SD);
    purrgo_logger_sd_service(HAL_GetTick());   /* шаг 9.1.5: лог на SD (пусто, пока не включён) */

    purrgo_fs_service(HAL_GetTick());          /* шаг 9.1.6: выключить SD после простоя */
    purrgo_load_end();
    purrgo_load_begin(PURRGO_LOAD_DISPLAY);
    purrgo_display_poll();                     /* шаг 9.1.7: драйвер дисплея (кадр, выключение аналога, сон HAT) */
    purrgo_load_end();
    purrgo_load_begin(PURRGO_LOAD_PRESLEEP);   /* до конца прохода: подготовка ко сну, сам сон не входит */
    {
      bool on_busy = false;

      s_eink_ms = purrgo_eink_wait_ms(&on_busy);
      if (on_busy && (s_eink_ms > PURRGO_EINK_BUSY_POLL_MS))
      {
        s_eink_ms = PURRGO_EINK_BUSY_POLL_MS;
      }
    }

    /* Шаг 8.3: в Stop 2 только с MSIS: PLL и HSI16 выключены (см. clock.h). В режиме slow это проверка регистров. */
    purrgo_clock_slow();

    /* При PRIMASK=1 ожидающее прерывание всё равно выводит из WFI, а флаг
     * проверяется без окна гонки между проверкой и входом в сон. */
    __disable_irq();
    if (!purrgo_app_main_busy() && (s_src_events == 0U)
        && (s_eink_ms != 0U))   /* драйвер дисплея ждёт опроса прямо сейчас (отправка кадра по SPI) */
    {
      /* false - будильник не поставлен: спать нельзя, пройти цикл ещё раз. */
      const uint32_t wake_ms = next_wake_ms();

      if (purrgo_timebase_wake_arm(wake_ms))
      {
        if (purrgo_sound_port_busy())
        {
          purrgo_load_enter(PURRGO_LOAD_SLEEP);
          __WFI();   /* шаг 9.1.17: TIM16 в Stop 2 не тактируется, пока звучит сигнал - только Sleep */
          purrgo_load_leave();
        }
        else
        /* Шаг 9.1.10: ядро занято (кадр, поиск) или дисплею нужен опрос через считанные мс: Stop 2 не оправдан, Sleep.
         * Шаг 9.1.12: приём GNSS стоит после ошибки - тоже Sleep, до следующего прохода. */
        if (!purrgo_app_main_stop2_allowed() || (s_eink_ms < PURRGO_APP_STOP2_MIN_MS) || !purrgo_gnss_io_stop_ready())
        {
          purrgo_load_enter(PURRGO_LOAD_SLEEP);
          __WFI();
          purrgo_load_leave();
        }
        else
        {
          purrgo_swd_off();   /* только перед Stop 2: Sleep отладку не мешает (swd_gate.h) */
#if PURRGO_WAKE_DIAG
          const uint32_t diag_t0 = HAL_GetTick();
#endif
          purrgo_load_enter(PURRGO_LOAD_STOP2);
          HAL_PWREx_EnterSTOP2Mode(PWR_STOPENTRY_WFI);
          purrgo_load_leave();
#if PURRGO_WAKE_DIAG
          {
            const uint32_t slept = HAL_GetTick() - diag_t0;

            if (slept > s_diag_max_ms)
            {
              s_diag_max_ms = slept;
            }
            if (slept >= (uint32_t)(PURRGO_WAKE_DIAG_MIN_MS))
            {
              s_diag_slept_ms = slept;
              s_diag_alarm_ms = wake_ms;
              s_diag_pending = true;
            }
          }
#endif
        }
      }
      purrgo_timebase_wake_disarm();
    }
    __enable_irq();
    purrgo_load_end();   /* PRESLEEP, loadmon.h */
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
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_LSI|RCC_OSCILLATORTYPE_MSI;
  RCC_OscInitStruct.LSIState = RCC_LSI_ON;
  RCC_OscInitStruct.MSIState = RCC_MSI_ON;
  RCC_OscInitStruct.MSICalibrationValue = RCC_MSICALIBRATION_DEFAULT;
  RCC_OscInitStruct.MSIClockRange = RCC_MSIRANGE_4;
  RCC_OscInitStruct.LSIDiv = RCC_LSI_DIV1;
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
  /* Шаг 9.1.19: метка и программный сброс; PURRGO_BOOT_GUARD_MAX таких перезапусков подряд - останов (reset_guard.h). */
  purrgo_reset_guard_fault_reset();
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
