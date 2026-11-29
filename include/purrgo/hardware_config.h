/* file: purrgo/hardware_config.h
 * PurrGo hardware configuration
 *
 * This file describes the physical hardware configuration for which
 * the current firmware/application is built.
 *
 * IMPORTANT:
 *   This is NOT user configuration.
 */

#ifndef PURRGO_HARDWARE_CONFIG_H
#define PURRGO_HARDWARE_CONFIG_H

#include "purrgo/gnss_hw_config.h"
#include "purrgo/power_config.h"

/*
 * Режим передачи на панель E-Ink (4 gray / 1 bit) выбирается не при сборке, а
 * по экрану: ядро вызывает display_set_mode() (purrgo/display_hal.h). Внутренний
 * framebuffer PurrGO в обоих режимах остаётся 2-битным.
 */

/*
 * ============================================================================
 * Display resolution
 * ============================================================================
 */

#define PURRGO_HW_DISPLAY_WIDTH_PX      176
#define PURRGO_HW_DISPLAY_HEIGHT_PX     264

/*
 * Область карты на экране: между верхней и нижней строками состояния
 * (по 9 px каждая). Используется и отрисовкой (ui_map.c), и контроллером карты
 * (шаг сдвига по вертикали считается от высоты области).
 */
#define PURRGO_MAP_STATUS_BAR_H_PX      9
#define PURRGO_MAP_VIEWPORT_HEIGHT_PX \
    (PURRGO_HW_DISPLAY_HEIGHT_PX - 2 * PURRGO_MAP_STATUS_BAR_H_PX)

/*
 * Перерисовка карты на экране карты (сдвиг кнопками, автоследование, масштаб):
 *   1 - частичное обновление по маске изменившихся пикселей (E-Ink 4 gray: ~1,3 с, без
 *       мигания; после EPD4G_PARTIALS_BEFORE_FULL частичных подряд драйвер сам делает
 *       полное обновление, чтобы сбросить следы);
 *   0 - полное обновление (~3 с, весь экран мигает), как раньше.
 * Вход на экран карты, смена режима панели и первое обновление всегда выполняются полными.
 */
#ifndef PURRGO_MAP_SHIFT_PARTIAL_REFRESH
#define PURRGO_MAP_SHIFT_PARTIAL_REFRESH 1
#endif

/*
 * Сколько перерисовок карты подряд выводятся частично, затем одно полное (сброс следов).
 * Сдвиг меняет почти весь кадр, поэтому лимит строже общего лимита драйвера (10 частичных):
 * на железе после 5 сдвигов подряд были видны следы.
 */
#ifndef PURRGO_MAP_SHIFT_PARTIALS_BEFORE_FULL
#define PURRGO_MAP_SHIFT_PARTIALS_BEFORE_FULL 4
#endif

/*
 * Шаг ручного сдвига карты за одно нажатие:
 *   по горизонтали - 1/PURRGO_MAP_PAN_STEP_X_DIV ширины окна карты (1/3),
 *   по вертикали   - 1/PURRGO_MAP_PAN_STEP_Y_DIV высоты окна карты (1/3).
 */
#ifndef PURRGO_MAP_PAN_STEP_X_DIV
#define PURRGO_MAP_PAN_STEP_X_DIV 3
#endif
#ifndef PURRGO_MAP_PAN_STEP_Y_DIV
#define PURRGO_MAP_PAN_STEP_Y_DIV 3
#endif

/*
 * --------------------------------------------------------------------------
 * Display diagonal
 * --------------------------------------------------------------------------
 */

#ifndef PURRGO_HW_DISPLAY_DIAGONAL_MM
#define PURRGO_HW_DISPLAY_DIAGONAL_MM   74 /* 2.7 дюйма = ~73.66 мм */
#endif

/*
 * --------------------------------------------------------------------------
 * Display color depth
 * --------------------------------------------------------------------------
 */

#ifndef PURRGO_HW_DISPLAY_BPP
#define PURRGO_HW_DISPLAY_BPP 2
#endif

/*
 * --------------------------------------------------------------------------
 * Звуковые сигналы (пьезоизлучатель, purrgo/sound.h)
 * --------------------------------------------------------------------------
 *
 * Пьезоизлучатель включён между PA6 (TIM16_CH1) и PB6 (TIM16_CH1N).
 *
 * HIGH: выводы переключаются в противофазе (мост), на излучателе +-3,3 В, то есть 6,6 В размаха.
 * LOW: переключается только PA6, а PB6 держится в Low (GPIO): размах 3,3 В, вдвое меньше,
 * то есть примерно на 6 дБ тише при той же форме сигнала (PURRGO_SOUND_LOW_SINGLE_ENDED).
 * Громкость не регулируется скважностью как основным способом: теория (амплитуда основной
 * гармоники пропорциональна sin(pi * D)) обещает падение, но у реального излучателя с резонансом
 * корпуса узкие импульсы звучат почти так же громко, зато меняют тембр. Скважности ниже
 * (особенно 10 % и 4 % у HIGH) - уже подобранные по месту значения, их можно менять независимо.
 */

/* Частота тона, Гц: около резонанса излучателя (пьезодиски 2-4,6 кГц). */
#ifndef PURRGO_SOUND_FREQ_HZ
#define PURRGO_SOUND_FREQ_HZ 4000U
#endif

/* LOW: 1 - питать излучатель одним выводом (PA6), PB6 в Low: размах вдвое меньше, около -6 дБ к HIGH; 0 - как HIGH (мост). */
#ifndef PURRGO_SOUND_LOW_SINGLE_ENDED
#define PURRGO_SOUND_LOW_SINGLE_ENDED 1
#endif

/*
 * Скважность, % периода (1..50), по классам сигнала (LOUD - ERROR и ARRIVED, MID - INFO,
 * QUIET - щелчок) и по настройке SOUND меню: HIGH - значения без суффикса, LOW - с суффиксом _LOW.
 * По умолчанию LOW повторяет скважности HIGH: тогда разница громкости - ровно уменьшенный размах
 * (PURRGO_SOUND_LOW_SINGLE_ENDED). Если LOW нужен ещё тише, уменьшайте скважности _LOW.
 */
#ifndef PURRGO_SOUND_DUTY_LOUD_PCT
#define PURRGO_SOUND_DUTY_LOUD_PCT 50U
#endif
#ifndef PURRGO_SOUND_DUTY_MID_PCT
#define PURRGO_SOUND_DUTY_MID_PCT 10U
#endif
#ifndef PURRGO_SOUND_DUTY_QUIET_PCT
#define PURRGO_SOUND_DUTY_QUIET_PCT 4U
#endif
#ifndef PURRGO_SOUND_DUTY_LOUD_LOW_PCT
#define PURRGO_SOUND_DUTY_LOUD_LOW_PCT PURRGO_SOUND_DUTY_LOUD_PCT
#endif
#ifndef PURRGO_SOUND_DUTY_MID_LOW_PCT
#define PURRGO_SOUND_DUTY_MID_LOW_PCT PURRGO_SOUND_DUTY_MID_PCT
#endif
#ifndef PURRGO_SOUND_DUTY_QUIET_LOW_PCT
#define PURRGO_SOUND_DUTY_QUIET_LOW_PCT PURRGO_SOUND_DUTY_QUIET_PCT
#endif

/* Длительности, мс. ERROR - один длинный; ARRIVED - два сигнала с паузой; INFO - короткий; CLICK - щелчок. */
#ifndef PURRGO_SOUND_ERROR_MS
#define PURRGO_SOUND_ERROR_MS 1200U
#endif
#ifndef PURRGO_SOUND_ARRIVED_MS
#define PURRGO_SOUND_ARRIVED_MS 200U
#endif
#ifndef PURRGO_SOUND_ARRIVED_GAP_MS
#define PURRGO_SOUND_ARRIVED_GAP_MS 150U
#endif
#ifndef PURRGO_SOUND_INFO_MS
#define PURRGO_SOUND_INFO_MS 100U
#endif
#ifndef PURRGO_SOUND_CLICK_MS
#define PURRGO_SOUND_CLICK_MS 3U
#endif

/* 1 - короткий сигнал INFO при первом фиксе GNSS после включения (отладка и удобство); 0 - не подавать. */
#ifndef PURRGO_SOUND_FIX_BEEP
#define PURRGO_SOUND_FIX_BEEP 1
#endif


#endif /* PURRGO_HARDWARE_CONFIG_H */
