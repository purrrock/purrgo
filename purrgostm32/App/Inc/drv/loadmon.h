/*
 * Профилировка загрузки ядра: какую долю времени МК проводит в Run, Sleep (WFI) и Stop 2. TODO P1, «доля времени ядра в Run».
 *
 * Включается -DPURRGO_LOAD_PROFILE=1 (по умолчанию 0: все вызовы - пустые макросы, кода нет). Раз в PURRGO_LOAD_REPORT_S
 * секунд в лог (всегда, независимо от PURRGO_LOG_LEVEL):
 *
 *   Load: 60.0 s: run 3.2% (fast 1.1%), sleep 0.4%, stop2 96.4%; wakes: stop2 14, sleep 52, fast frames 2; log 4 ms
 *
 *   run    всё остальное время: окно минус Sleep минус Stop 2. Включает работу на 4 МГц (MSIS), кадры на 80 МГц, SPI (SD, HAT),
 *          обмен с GNSS, вывод в лог;
 *   fast   часть run, проведённая на 80 МГц (кадры ядра в app_main.c); остальной run идёт на 4 МГц;
 *   sleep  обычный WFI (занятое ядро, ожидание дисплея, звук, приём GNSS после ошибки);
 *   stop2  время внутри HAL_PWREx_EnterSTOP2Mode();
 *   log    сколько мс заняла печать предыдущей строки Load (она попадает в run следующего окна).
 *
 * Точность: время - HAL_GetTick() (1 мс). Каждый вход в сон меряется с погрешностью до 1 мс, поэтому при частых коротких
 * пробуждениях (десятки в секунду) доля run завышена или занижена на единицы процентов; для вывода «run - единицы процентов
 * или десятки» этого достаточно. Ток по долям не пересчитывается: сопоставляйте с током логгера (CSV) и docs/power.md.
 */
#ifndef PURRGO_LOADMON_H
#define PURRGO_LOADMON_H

#include <stdint.h>

#ifndef PURRGO_LOAD_PROFILE
#define PURRGO_LOAD_PROFILE 0
#endif

/* Период отчёта, с. */
#ifndef PURRGO_LOAD_REPORT_S
#define PURRGO_LOAD_REPORT_S 60U
#endif

typedef enum
{
  PURRGO_LOAD_SLEEP = 0,
  PURRGO_LOAD_STOP2 = 1
} purrgo_load_kind_t;

#if PURRGO_LOAD_PROFILE

/* Перед __WFI() / входом в Stop 2 и сразу после выхода. */
void purrgo_load_enter(purrgo_load_kind_t kind);
void purrgo_load_leave(void);
/* Кадр, посчитанный на 80 МГц, длился ms. */
void purrgo_load_fast(uint32_t ms);
/* Раз в проход главного цикла: печатает отчёт, когда окно закончилось. Вне сна и вне прерываний. */
void purrgo_load_service(uint32_t now);

#else

#define purrgo_load_enter(kind) ((void)(kind))
#define purrgo_load_leave()     ((void)0)
#define purrgo_load_fast(ms)    ((void)(ms))
#define purrgo_load_service(now) ((void)(now))

#endif

#endif /* PURRGO_LOADMON_H */
