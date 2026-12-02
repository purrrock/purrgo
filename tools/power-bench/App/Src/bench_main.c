#include "bench.h"
#include "rtc.h"
#include "usart.h"
#include "icache.h"
#include <string.h>

extern uint32_t _estack;

/* ------------------------------------------------------------------ */
/* Таблица шагов                                                       */
/* ------------------------------------------------------------------ */
typedef enum {
  K_RUN_LOOP, K_RUN_STREAM, K_RUN_RAM, K_SLEEP,
  K_STOP0, K_STOP1, K_STOP2, K_STOP3, K_STANDBY, K_SHUTDOWN
} kind_t;

#define F_ICACHE_OFF (1U << 0) /* выключить ICACHE на время шага */
#define F_RAM_MIN    (1U << 1) /* Stop: удерживать только SRAM1 page 1 (первые 64 КБ) */
#define F_SRAM2_RET  (1U << 2) /* Standby: удерживать SRAM2 */
#define F_FLASH_PD   (1U << 3) /* Sleep: Flash в power-down */

typedef struct {
  const char *name;
  kind_t kind;
  uint8_t clk;
  uint8_t flags;
} step_t;

static const step_t k_steps[] = {
  /*  0 */ {"RUN loop, Flash, ICACHE on",          K_RUN_LOOP,   BENCH_CLK_160,   0},
  /*  1 */ {"RUN loop, Flash, ICACHE off",         K_RUN_LOOP,   BENCH_CLK_160,   F_ICACHE_OFF},
  /*  2 */ {"RUN 16 KB stream, Flash, ICACHE on",  K_RUN_STREAM, BENCH_CLK_160,   0},
  /*  3 */ {"RUN loop, SRAM, ICACHE off",          K_RUN_RAM,    BENCH_CLK_160,   F_ICACHE_OFF},
  /*  4 */ {"RUN loop, Flash, ICACHE on",          K_RUN_LOOP,   BENCH_CLK_80,    0},
  /*  5 */ {"RUN loop, Flash, ICACHE off",         K_RUN_LOOP,   BENCH_CLK_80,    F_ICACHE_OFF},
  /*  6 */ {"RUN 16 KB stream, Flash, ICACHE on",  K_RUN_STREAM, BENCH_CLK_80,    0},
  /*  7 */ {"RUN loop, SRAM, ICACHE off",          K_RUN_RAM,    BENCH_CLK_80,    F_ICACHE_OFF},
  /*  8 */ {"RUN loop, Flash, ICACHE on",          K_RUN_LOOP,   BENCH_CLK_16_R2, 0},
  /*  9 */ {"RUN loop, Flash, ICACHE on",          K_RUN_LOOP,   BENCH_CLK_16_R4, 0},
  /* 10 */ {"RUN loop, Flash, ICACHE on",          K_RUN_LOOP,   BENCH_CLK_4M,    0},
  /* 11 */ {"RUN loop, Flash, ICACHE on",          K_RUN_LOOP,   BENCH_CLK_1M,    0},
  /* 12 */ {"SLEEP",                               K_SLEEP,      BENCH_CLK_160,   0},
  /* 13 */ {"SLEEP",                               K_SLEEP,      BENCH_CLK_80,    0},
  /* 14 */ {"SLEEP",                               K_SLEEP,      BENCH_CLK_16_R2, 0},
  /* 15 */ {"SLEEP",                               K_SLEEP,      BENCH_CLK_4M,    0},
  /* 16 */ {"SLEEP, Flash power-down",             K_SLEEP,      BENCH_CLK_4M,    F_FLASH_PD},
  /* 17 */ {"SLEEP",                               K_SLEEP,      BENCH_CLK_1M,    0},
  /* 18 */ {"STOP 0, all SRAM retained",           K_STOP0,      BENCH_CLK_4M,    0},
  /* 19 */ {"STOP 1, all SRAM retained",           K_STOP1,      BENCH_CLK_4M,    0},
  /* 20 */ {"STOP 2, all SRAM retained",           K_STOP2,      BENCH_CLK_4M,    0},
  /* 21 */ {"STOP 3, all SRAM retained",           K_STOP3,      BENCH_CLK_4M,    0},
  /* 22 */ {"STOP 1, SRAM1 page1 only",            K_STOP1,      BENCH_CLK_4M,    F_RAM_MIN},
  /* 23 */ {"STOP 2, SRAM1 page1 only",            K_STOP2,      BENCH_CLK_4M,    F_RAM_MIN},
  /* 24 */ {"STOP 3, SRAM1 page1 only",            K_STOP3,      BENCH_CLK_4M,    F_RAM_MIN},
  /* 25 */ {"STANDBY, RTC on LSE",                 K_STANDBY,    BENCH_CLK_4M,    0},
  /* 26 */ {"STANDBY, RTC on LSE, SRAM2 retained", K_STANDBY,    BENCH_CLK_4M,    F_SRAM2_RET},
  /* 27 */ {"SHUTDOWN, RTC on LSE",                K_SHUTDOWN,   BENCH_CLK_4M,    0},
  /* 28 */ {"RUN loop, Flash, ICACHE on",          K_RUN_LOOP,   BENCH_CLK_80_R1, 0},
  /* 29 */ {"SLEEP",                               K_SLEEP,      BENCH_CLK_80_R1, 0},
};
#define STEP_COUNT ((uint32_t)(sizeof(k_steps) / sizeof(k_steps[0])))

#define LOG_CLK BENCH_CLK_16_R2

/* ------------------------------------------------------------------ */
/* Лог через USART1 (только между шагами)                              */
/* ------------------------------------------------------------------ */
static void log_puts(const char *s)
{
  (void)HAL_UART_Transmit(&huart1, (const uint8_t *)s, (uint16_t)strlen(s), 200);
}

static void log_putu(uint32_t v)
{
  char b[11];
  int i = 10;
  b[i] = 0;
  do { b[--i] = (char)('0' + (v % 10U)); v /= 10U; } while (v != 0U);
  log_puts(&b[i]);
}

static void log_open(void)  { MX_USART1_UART_Init(); }
static void log_close(void) { (void)HAL_UART_DeInit(&huart1); }

/* ------------------------------------------------------------------ */
/* Состояние в TAMP backup                                             */
/* ------------------------------------------------------------------ */
static void bkp_enable_access(void)
{
  __HAL_RCC_PWR_CLK_ENABLE();
  HAL_PWR_EnableBkUpAccess();
}

int bench_rtc_already_initialized(void)
{
  return HAL_RTCEx_BKUPRead(&hrtc, BENCH_BKP_REG_MAGIC) == BENCH_BKP_MAGIC;
}

static void bkp_arm_resume(uint32_t next, uint32_t cycle)
{
  HAL_RTCEx_BKUPWrite(&hrtc, BENCH_BKP_REG_NEXT, next);
  HAL_RTCEx_BKUPWrite(&hrtc, BENCH_BKP_REG_CYCLE, cycle);
  HAL_RTCEx_BKUPWrite(&hrtc, BENCH_BKP_REG_RESUME, 1U);
}

static void bkp_clear_resume(void)
{
  HAL_RTCEx_BKUPWrite(&hrtc, BENCH_BKP_REG_RESUME, 0U);
}

/* ------------------------------------------------------------------ */
/* Таймер шага: RTC wake-up timer, 1 Гц (LSE, предделители 127/255)    */
/* ------------------------------------------------------------------ */
static volatile uint8_t g_wake;

void HAL_RTCEx_WakeUpTimerEventCallback(RTC_HandleTypeDef *h)
{
  (void)h;
  g_wake = 1U;
}

static void wakeup_arm(uint32_t seconds)
{
  (void)HAL_RTCEx_DeactivateWakeUpTimer(&hrtc);
  g_wake = 0U;
  if (HAL_RTCEx_SetWakeUpTimer_IT(&hrtc, seconds - 1U, RTC_WAKEUPCLOCK_CK_SPRE_16BITS, 0U) != HAL_OK) {
    Error_Handler();
  }
}

/* ------------------------------------------------------------------ */
/* GPIO: тактирование портов выключаем на время замера                 */
/* ------------------------------------------------------------------ */
static void gpio_clocks(int on)
{
  if (on) {
    __HAL_RCC_GPIOA_CLK_ENABLE(); __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE(); __HAL_RCC_GPIOH_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_SLEEP_ENABLE(); __HAL_RCC_GPIOB_CLK_SLEEP_ENABLE();
    __HAL_RCC_GPIOC_CLK_SLEEP_ENABLE(); __HAL_RCC_GPIOH_CLK_SLEEP_ENABLE();
  } else {
    __HAL_RCC_GPIOA_CLK_DISABLE(); __HAL_RCC_GPIOB_CLK_DISABLE();
    __HAL_RCC_GPIOC_CLK_DISABLE(); __HAL_RCC_GPIOH_CLK_DISABLE();
    __HAL_RCC_GPIOA_CLK_SLEEP_DISABLE(); __HAL_RCC_GPIOB_CLK_SLEEP_DISABLE();
    __HAL_RCC_GPIOC_CLK_SLEEP_DISABLE(); __HAL_RCC_GPIOH_CLK_SLEEP_DISABLE();
  }
}

/* ------------------------------------------------------------------ */
/* Удержание SRAM в Stop                                               */
/* ------------------------------------------------------------------ */
#define SRAM1_UPPER (PWR_SRAM1_PAGE2_STOP | PWR_SRAM1_PAGE3_STOP)

static void stop_ram_apply(int minimal)
{
  if (minimal) {
    HAL_PWREx_DisableRAMsContentStopRetention(SRAM1_UPPER);
    HAL_PWREx_DisableRAMsContentStopRetention(PWR_SRAM2_FULL_STOP);
    HAL_PWREx_DisableRAMsContentStopRetention(PWR_SRAM3_FULL_STOP);
    HAL_PWREx_DisableRAMsContentStopRetention(PWR_SRAM4_FULL_STOP);
  } else {
    HAL_PWREx_EnableRAMsContentStopRetention(SRAM1_UPPER);
    HAL_PWREx_EnableRAMsContentStopRetention(PWR_SRAM2_FULL_STOP);
    HAL_PWREx_EnableRAMsContentStopRetention(PWR_SRAM3_FULL_STOP);
    HAL_PWREx_EnableRAMsContentStopRetention(PWR_SRAM4_FULL_STOP);
  }
}

/* Стек должен лежать в первых 64 КБ SRAM1 (см. STM32U585xx_BENCH.ld) */
static int stack_in_sram1_page1(void)
{
  return ((uint32_t)&_estack) <= 0x20010000UL;
}

/* ------------------------------------------------------------------ */
/* Выполнение шага                                                     */
/* ------------------------------------------------------------------ */
static void work_until_wake(kind_t kind)
{
  uint32_t guard = 0;
  while (g_wake == 0U) {
    switch (kind) {
    case K_RUN_LOOP:   bench_work_loop(2000U); break;
    case K_RUN_RAM:    bench_work_ram(2000U);  break;
    default:
      for (guard = 0; guard < 10U; guard++) bench_stream_once();
      break;
    }
  }
}

static void sleep_until_wake(void)
{
  while (g_wake == 0U) {
    HAL_PWR_EnterSLEEPMode(PWR_MAINREGULATOR_ON, PWR_SLEEPENTRY_WFI);
  }
}

static void stop_until_wake(kind_t kind)
{
  while (g_wake == 0U) {
    switch (kind) {
    case K_STOP0: HAL_PWR_EnterSTOPMode(PWR_MAINREGULATOR_ON, PWR_STOPENTRY_WFI); break;
    case K_STOP1: HAL_PWREx_EnterSTOP1Mode(PWR_STOPENTRY_WFI); break;
    case K_STOP2: HAL_PWREx_EnterSTOP2Mode(PWR_STOPENTRY_WFI); break;
    default:      HAL_PWREx_EnterSTOP3Mode(PWR_STOPENTRY_WFI); break;
    }
    if (__HAL_RTC_WAKEUPTIMER_GET_FLAG(&hrtc, RTC_FLAG_WUTF) != 0U) g_wake = 1U;
  }
}

/* Stop 3, Standby и Shutdown не просыпаются от RTC через EXTI/NVIC: событие RTC
 * должно прийти на линию пробуждения PWR. В STM32U5 RTC - внутренний источник
 * (выбор источника 3) для WKUP6/7/8. В примерах ST для RTC WUT используется
 * PWR_WAKEUP_PIN7_HIGH_3; на случай, если WUT приходит не на WKUP6, включаем все три. */
static void rtc_wakeup_flags_clear(void)
{
  __HAL_PWR_CLEAR_FLAG(PWR_WAKEUP_FLAG6);
  __HAL_PWR_CLEAR_FLAG(PWR_WAKEUP_FLAG7);
  __HAL_PWR_CLEAR_FLAG(PWR_WAKEUP_FLAG8);
}

static void rtc_wakeup_line_enable(void)
{
  rtc_wakeup_flags_clear();
  HAL_PWR_EnableWakeUpPin(PWR_WAKEUP_PIN6_HIGH_3);
  HAL_PWR_EnableWakeUpPin(PWR_WAKEUP_PIN7_HIGH_3);
  HAL_PWR_EnableWakeUpPin(PWR_WAKEUP_PIN8_HIGH_3);
}

static void rtc_wakeup_line_disable(void)
{
  HAL_PWR_DisableWakeUpPin(PWR_WAKEUP_PIN6);
  HAL_PWR_DisableWakeUpPin(PWR_WAKEUP_PIN7);
  HAL_PWR_DisableWakeUpPin(PWR_WAKEUP_PIN8);
  rtc_wakeup_flags_clear();
}

/* Выход из Stop 3 приходит прерыванием PWR_S3WU, его нужно разрешить и обслужить
 * (иначе МК остаётся в Stop 3). */
void PWR_S3WU_IRQHandler(void)
{
  HAL_PWREx_S3WU_IRQHandler(PWR_WAKEUP_PIN1 | PWR_WAKEUP_PIN2 | PWR_WAKEUP_PIN3 | PWR_WAKEUP_PIN4 |
                            PWR_WAKEUP_PIN5 | PWR_WAKEUP_PIN6 | PWR_WAKEUP_PIN7 | PWR_WAKEUP_PIN8);
}

static void marker_pins_for_standby(void)
{
  /* MARK остаётся в High и в Standby/Shutdown (внутренний pull-up) */
  (void)HAL_PWREx_EnableGPIOPullUp(PWR_GPIO_B, PWR_GPIO_BIT_0);
  HAL_PWREx_EnablePullUpPullDownConfig();
}

static int run_step(uint32_t cycle, uint32_t idx, uint32_t next)
{
  const step_t *s = &k_steps[idx];

  /* --- лог на безопасной частоте --- */
  if (bench_clk_apply(LOG_CLK) != HAL_OK) Error_Handler();
  log_open();
  log_puts("[bench] cycle "); log_putu(cycle);
  log_puts(" step "); log_putu(idx);
  log_puts("/"); log_putu(STEP_COUNT - 1U);
  log_puts(": "); log_puts(s->name);
  log_puts(" @ "); log_puts(bench_clk_name((bench_clk_id_t)s->clk));
  log_puts(", "); log_putu(BENCH_STEP_SECONDS); log_puts(" s\r\n");

  if ((s->flags & F_RAM_MIN) != 0U && !stack_in_sram1_page1()) {
    log_puts("[bench]   SKIP: stack is not in SRAM1 page 1, use STM32U585xx_BENCH.ld\r\n");
    log_close();
    return 0;
  }
  log_close();

  /* --- подготовка --- */
  if (bench_clk_apply((bench_clk_id_t)s->clk) != HAL_OK) Error_Handler();
  if ((s->flags & F_ICACHE_OFF) != 0U) (void)HAL_ICACHE_Disable();
  if ((s->flags & F_FLASH_PD) != 0U) SET_BIT(FLASH->ACR, FLASH_ACR_SLEEP_PD);
  wakeup_arm(BENCH_STEP_SECONDS);

  const int is_stop = (s->kind >= K_STOP0 && s->kind <= K_STOP3);
  if (is_stop) stop_ram_apply((s->flags & F_RAM_MIN) != 0U);

  if (s->kind == K_STANDBY || s->kind == K_SHUTDOWN || s->kind == K_STOP3) {
    /* Из этих режимов возможен выход через сброс: запоминаем, что делать дальше */
    bkp_arm_resume(next, cycle);
    rtc_wakeup_line_enable();
  }
  if (s->kind == K_STANDBY) {
    if ((s->flags & F_SRAM2_RET) != 0U) HAL_PWREx_EnableSRAM2ContentStandbyRetention(PWR_SRAM2_FULL_STANDBY);
    else                                HAL_PWREx_DisableSRAM2ContentStandbyRetention(PWR_SRAM2_FULL_STANDBY);
  }
  if (s->kind == K_STANDBY || s->kind == K_SHUTDOWN) marker_pins_for_standby();

  /* --- замер: MARK=High, порты и тик выключены --- */
  HAL_GPIO_WritePin(MARK_GPIO_Port, MARK_Pin, GPIO_PIN_SET);
  gpio_clocks(0);
  HAL_SuspendTick();

  switch (s->kind) {
  case K_RUN_LOOP:
  case K_RUN_STREAM:
  case K_RUN_RAM:  work_until_wake(s->kind); break;
  case K_SLEEP:    sleep_until_wake(); break;
  case K_STOP0:
  case K_STOP1:
  case K_STOP2:
  case K_STOP3:    stop_until_wake(s->kind); break;
  case K_STANDBY:  HAL_PWR_EnterSTANDBYMode(); for (;;) { } /* выход только через сброс */
  case K_SHUTDOWN: HAL_PWREx_EnterSHUTDOWNMode(); for (;;) { }
  }

  /* --- возврат (Run/Sleep/Stop, а также Stop 3, если он не сбросил систему) --- */
  HAL_ResumeTick();
  gpio_clocks(1);
  HAL_GPIO_WritePin(MARK_GPIO_Port, MARK_Pin, GPIO_PIN_RESET);
  (void)HAL_RTCEx_DeactivateWakeUpTimer(&hrtc);
  rtc_wakeup_line_disable();
  if (is_stop) stop_ram_apply(0);
  if ((s->flags & F_FLASH_PD) != 0U) CLEAR_BIT(FLASH->ACR, FLASH_ACR_SLEEP_PD);
  (void)HAL_ICACHE_Enable();
  bkp_clear_resume();
  return 0;
}

/* ------------------------------------------------------------------ */
/* Точка входа                                                         */
/* ------------------------------------------------------------------ */
void bench_run(void)
{
  uint32_t idx = 0U, cycle = 0U;
  int resumed = 0;

  bkp_enable_access();
  /* Генерируемый MX_RTC_Init взводит WUT с нулевым счётчиком: гасим */
  (void)HAL_RTCEx_DeactivateWakeUpTimer(&hrtc);
  HAL_PWREx_DisablePullUpPullDownConfig();
  rtc_wakeup_line_disable();
  HAL_NVIC_SetPriority(PWR_S3WU_IRQn, 0, 0);
  HAL_NVIC_EnableIRQ(PWR_S3WU_IRQn);

  if (HAL_RTCEx_BKUPRead(&hrtc, BENCH_BKP_REG_MAGIC) != BENCH_BKP_MAGIC) {
    HAL_RTCEx_BKUPWrite(&hrtc, BENCH_BKP_REG_MAGIC, BENCH_BKP_MAGIC);
    bkp_clear_resume();
    HAL_RTCEx_BKUPWrite(&hrtc, BENCH_BKP_REG_NEXT, 0U);
    HAL_RTCEx_BKUPWrite(&hrtc, BENCH_BKP_REG_CYCLE, 0U);
  } else if (HAL_RTCEx_BKUPRead(&hrtc, BENCH_BKP_REG_RESUME) == 1U) {
    idx = HAL_RTCEx_BKUPRead(&hrtc, BENCH_BKP_REG_NEXT);
    cycle = HAL_RTCEx_BKUPRead(&hrtc, BENCH_BKP_REG_CYCLE);
    bkp_clear_resume();
    resumed = 1;
  }

  if (bench_clk_apply(LOG_CLK) != HAL_OK) Error_Handler();
  log_open();
  log_puts(resumed ? "\r\n[bench] wake-up from deep mode, resuming\r\n"
                   : "\r\n[bench] ===== power-bench start =====\r\n");
  log_puts("[bench] steps: "); log_putu(STEP_COUNT);
  log_puts(", step time: "); log_putu(BENCH_STEP_SECONDS); log_puts(" s\r\n");
  log_close();

#if BENCH_ONLY_STEP >= 0
  idx = (uint32_t)BENCH_ONLY_STEP;
#endif

  for (;;) {
    if (idx >= STEP_COUNT) {
      idx = 0U;
      cycle++;
#if !BENCH_REPEAT
      bench_clk_apply(LOG_CLK);
      log_open(); log_puts("[bench] ===== done =====\r\n"); log_close();
      for (;;) { HAL_PWR_EnterSLEEPMode(PWR_MAINREGULATOR_ON, PWR_SLEEPENTRY_WFI); }
#endif
    }
#if BENCH_ONLY_STEP >= 0
    (void)run_step(cycle, idx, idx);
#else
    (void)run_step(cycle, idx, idx + 1U);
    idx++;
#endif
  }
}
