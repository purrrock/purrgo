/*
 * Профилировка загрузки ядра: какую долю времени МК проводит в Run, Sleep (WFI) и Stop 2 и на что тратится Run.
 * TODO P1, «доля времени ядра в Run».
 *
 * Включается -DPURRGO_LOAD_PROFILE=1 (по умолчанию 0: все вызовы - пустые макросы, кода нет). Раз в PURRGO_LOAD_REPORT_S
 * секунд в лог (всегда, независимо от PURRGO_LOG_LEVEL) две строки:
 *
 *   Load: state 0>12 60.1 s: run 27.1%, sleep 1.1%, stop2 71.6%; wakes: stop2 485, sleep 40, frames 28 (80 MHz 3.3%)
 *   Run: app 1.2%, gnss 0.9%, render 3.4%, disp 18.0%, sd 0.2%, log 0.1%, other 3.3%
 *
 *   state  состояние автомата приложения (purrgo_state_t, app_fsm.h) в начале и в конце окна; "0" - не менялось. 0 MAP,
 *          1 TRIP_COMPUTER, 2 MENU_MAIN, 3 MENU_CONFIG, ... 11 BOOK_LIST, 12 BOOK_READ, 13 BOOK_SEARCH_INPUT,
 *          14 TRACKER_SCREEN_OFF, 15 FAULT_HALT;
 *   run    всё время вне сна: сумма строки Run (доли от всего окна, а не от run);
 *   sleep  обычный WFI (занятое ядро, ожидание дисплея, звук);
 *   stop2  время внутри HAL_PWREx_EnterSTOP2Mode();
 *   frames кадры, посчитанные на 80 МГц, и доля окна на 80 МГц (кадр = render);
 *   app    purrgo_app_tick(), кнопки и их обработка (без кадра);
 *   gnss   разбор байтов GNSS и сессия приёмника (gnss_poll);
 *   render кадр: счёт ядра, чтение карты с SD по ходу кадра (80 МГц, если удалось);
 *   disp   purrgo_display_poll() без pack и spi: драйвер дисплея, передача кадра по SPI, опрос BUSY, сон HAT;
 *   sd     лог на SD и парковка карты (purrgo_logger_sd_service, purrgo_fs_service);
 *   log    вывод в UART (purrgo_log), включая сами строки Load/Run;
 *   Run2: pack, spi - из disp: упаковка кадра для панели и передача по SPI (остаток disp - конечный автомат драйвера, GPIO);
 *         presleep, postwake - накладные расходы пробуждения (раньше сидели в other).
 *   other  остальной цикл: IWDG, кнопки питания, звук, вход и выход из сна, прерывания вне перечисленного.
 *
 * Учёт эксклюзивный: вложенный участок (лог внутри gnss) списывается на вложенный, поэтому сумма категорий run равна run.
 * Точность: время - HAL_GetTick() (1 мс). Короткие участки (<1 мс) попадают в категорию, на которую пришлась смена тика, то
 * есть статистически: доли надёжны на окне в десятки секунд, а не на отдельном кадре. Ток по долям не пересчитывается:
 * сопоставляйте с током логгера (CSV) и docs/power.md.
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
  PURRGO_LOAD_APP = 0,
  PURRGO_LOAD_GNSS,
  PURRGO_LOAD_RENDER,
  PURRGO_LOAD_DISPLAY,
  PURRGO_LOAD_SD,
  PURRGO_LOAD_LOG,
  PURRGO_LOAD_PACK,       /* epd4g: упаковка кадра в строки для панели (plane_step без SPI) */
  PURRGO_LOAD_SPI,        /* epd4g: HAL_SPI_Transmit() (CPU ждёт на 4 МГц) */
  PURRGO_LOAD_PRESLEEP,   /* главный цикл: подготовка ко сну (будильник, SWD, выбор Sleep/Stop 2) и выход из него */
  PURRGO_LOAD_POSTWAKE,   /* главный цикл: начало прохода после пробуждения (IWDG, события питания, звук) */
  PURRGO_LOAD_CAT_COUNT   /* "other" - время вне участков, отдельной категории нет */
} purrgo_load_cat_t;

typedef enum
{
  PURRGO_LOAD_SLEEP = 0,
  PURRGO_LOAD_STOP2 = 1
} purrgo_load_kind_t;

#if PURRGO_LOAD_PROFILE

/* Участок кода категории cat: begin/end парами, вложение до 4 уровней. */
void purrgo_load_begin(purrgo_load_cat_t cat);
void purrgo_load_end(void);
/* Перед __WFI() / входом в Stop 2 и сразу после выхода. */
void purrgo_load_enter(purrgo_load_kind_t kind);
void purrgo_load_leave(void);
/* Кадр, посчитанный на 80 МГц, длился ms. */
void purrgo_load_fast(uint32_t ms);
/* Раз в проход главного цикла: печатает отчёт, когда окно закончилось. state - purrgo_app_get_state(). */
void purrgo_load_service(uint32_t now, int state);

#else

#define purrgo_load_begin(cat)        ((void)(cat))
#define purrgo_load_end()             ((void)0)
#define purrgo_load_enter(kind)       ((void)(kind))
#define purrgo_load_leave()           ((void)0)
#define purrgo_load_fast(ms)          ((void)(ms))
#define purrgo_load_service(now, st)  ((void)(now), (void)(st))

#endif

#endif /* PURRGO_LOADMON_H */
