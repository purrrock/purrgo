/*
 * Переключение тактирования. Шаг 8.3 плана (Plan.md).
 *
 * Два режима:
 *   slow  MSIS 4 МГц, Scale 4, 0 WS - так настраивает SystemClock_Config() (CubeMX) и так МК спит в Stop 2;
 *   fast  80 МГц от PLL1 (HSI16, M=1, N=10, R=2, как в старом проекте), Scale 2, 2 WS, EPOD booster - для работы навигатора.
 * CubeMX не меняется: режим fast поднимается и снимается только этим модулем.
 *
 * Правила:
 *   - перед каждым входом в Stop 2 вызывать purrgo_clock_slow(): PLL и HSI16 выключены (урок этапа 3). Приём GNSS на
 *     HSI16 это не трогает: LPUART1 сам запрашивает HSI16, бит HSION ему не нужен;
 *   - переключать только из основного цикла, не во время обмена по SPI и вывода звука;
 *   - батареи всегда измеряются в режиме slow: purrgo_battery_measure() сам понижает частоту и возвращает её;
 *   - всё, что зависит от частоты шин, считает делители от фактической частоты: SPI1 (hat_power.c), SPI2 (sd_drv.c),
 *     TIM16 (buzzer.c), USART1 (log.c, HAL_UART_Init() на каждую строку). LPUART1 в окне GNSS тактируется
 *     от HSI16 только при PURRGO_STAGE7_GNSS_STOP=1: без него смена частоты во время окна ломает скорость порта.
 */
#ifndef PURRGO_CLOCK_H
#define PURRGO_CLOCK_H

#include <stdbool.h>
#include <stdint.h>

/*
 * 1 (-DPURRGO_STAGE8_CLOCK_TEST=1): проверка шага 8.3 (clock_test.c) при старте и по каждому нажатию кнопки. Проверки
 * SD и дисплея при старте (PURRGO_STAGE5_SD_TEST, PURRGO_STAGE6_EINK_TEST), если включены, идут на 80 МГц.
 * По умолчанию 0: прошивка всё время на MSIS 4 МГц.
 */
#ifndef PURRGO_STAGE8_CLOCK_TEST
#define PURRGO_STAGE8_CLOCK_TEST 0
#endif

/* Длительность каждой фазы проверки, с (1..10): время на чтение мультиметра. */
#ifndef PURRGO_STAGE8_CLOCK_HOLD_S
#define PURRGO_STAGE8_CLOCK_HOLD_S 5
#endif

/* Перейти на 80 МГц. false - не вышло, тактирование возвращено в slow. Повторный вызов ничего не делает (true). */
bool purrgo_clock_fast(void);

/* Вернуться на MSIS 4 МГц, выключить PLL1 и HSI16, Scale 4. В режиме slow только проверяет регистры. */
void purrgo_clock_slow(void);

/* true - SYSCLK от PLL (режим fast). */
bool purrgo_clock_is_fast(void);

/* Делитель SPI (SPI_BAUDRATEPRESCALER_x): наименьший, при котором pclk_hz / делитель <= max_hz (не больше /256). */
uint32_t purrgo_clock_spi_prescaler(uint32_t pclk_hz, uint32_t max_hz);

#if PURRGO_STAGE8_CLOCK_TEST
/* Фазы: 4 МГц нагрузка, 80 МГц нагрузка, 80 МГц Sleep, возврат. Результаты в лог (clock_test.c). */
void purrgo_clock_test_run(void);
#endif

#endif /* PURRGO_CLOCK_H */
