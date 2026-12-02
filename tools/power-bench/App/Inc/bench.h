/**
 * power-bench: измерение потребления STM32U585 в разных режимах.
 *
 * Параметры сборки (задаются как -D... или правкой ниже):
 *   BENCH_STEP_SECONDS  длительность каждого шага, с (по умолчанию 10)
 *   BENCH_ONLY_STEP     номер шага, который гонять бесконечно; -1 = вся последовательность
 *   BENCH_REPEAT        1 = после последнего шага начать цикл заново, 0 = остановиться
 */
#ifndef BENCH_H
#define BENCH_H

#include "main.h"
#include <stdint.h>

#ifndef BENCH_STEP_SECONDS
#define BENCH_STEP_SECONDS 10U
#endif
#ifndef BENCH_ONLY_STEP
#define BENCH_ONLY_STEP (-1)
#endif
#ifndef BENCH_REPEAT
#define BENCH_REPEAT 1
#endif

/* Резервные регистры TAMP: состояние переживает Standby/Shutdown */
#define BENCH_BKP_MAGIC   0x50574231UL /* "PWB1" */
#define BENCH_BKP_REG_MAGIC  RTC_BKP_DR0
#define BENCH_BKP_REG_NEXT   RTC_BKP_DR1 /* следующий шаг после пробуждения */
#define BENCH_BKP_REG_RESUME RTC_BKP_DR2 /* 1 = ждём пробуждения из глубокого режима */
#define BENCH_BKP_REG_CYCLE  RTC_BKP_DR3

/* Профили тактирования (bench_clock.c) */
typedef enum {
  BENCH_CLK_160 = 0,   /* PLL, Range 1 */
  BENCH_CLK_80,        /* PLL, Range 2 */
  BENCH_CLK_16_R2,     /* HSI16, Range 2 */
  BENCH_CLK_16_R4,     /* HSI16, Range 4 */
  BENCH_CLK_4M,        /* MSI 4 МГц, Range 4 */
  BENCH_CLK_1M,        /* MSI 1 МГц, Range 4 */
  BENCH_CLK_80_R1,     /* PLL 80 МГц, Range 1 (для сравнения с Range 2) */
  BENCH_CLK_COUNT
} bench_clk_id_t;

HAL_StatusTypeDef bench_clk_apply(bench_clk_id_t id);
const char *bench_clk_name(bench_clk_id_t id);

/* Нагрузки (bench_work.c) */
void bench_work_loop(uint32_t iters);      /* короткий цикл из Flash */
void bench_work_ram(uint32_t iters);       /* тот же цикл, исполняется из SRAM */
void bench_stream_once(void);              /* 16 КБ линейного кода из Flash */

/* Главная точка входа (bench_main.c) */
void bench_run(void);

/* true, если RTC уже настроен прошлым запуском (используется в rtc.c) */
int bench_rtc_already_initialized(void);

#endif /* BENCH_H */
