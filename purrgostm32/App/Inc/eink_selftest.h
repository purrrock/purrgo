/*
 * Шаг 6.2: проверка дисплея. Вывод одного кадра на E-Ink HAT и возврат во сон.
 *
 * PURRGO_STAGE6_EINK_TEST = 1 (-DPURRGO_STAGE6_EINK_TEST=1): purrgo_eink_selftest() при старте будит линии HAT
 * (purrgo_hat_wake_lines(): SPI1 включён, CS, RST, DC = High), инициализирует панель (epd4g_init()), выводит тестовый
 * кадр 4 gray (четыре горизонтальные полосы: чёрный, тёмно-серый, светло-серый, белый, с чёрной рамкой по краю) полным
 * обновлением (epd4g_full(), блокирующее), снимает питание аналога панели (epd4g_power_off()) и усыпляет линии HAT
 * (purrgo_hat_sleep_lines(): RST = Low, SPI1 выключен, остальные линии Low, BUSY в Analog). Картинка на панели остаётся.
 * Результаты и времена - в лог. Без флага функция пустая: ни SPI1, ни epd4g не используются.
 *
 * Варианты сна панели после кадра (deep sleep, сон линий HAT) выбираются PURRGO_STAGE6_EINK_SLEEP (шаг 6.3).
 */
#ifndef PURRGO_EINK_SELFTEST_H
#define PURRGO_EINK_SELFTEST_H

#ifndef PURRGO_STAGE6_EINK_TEST
#define PURRGO_STAGE6_EINK_TEST 0
#endif

/*
 * Шаг 6.3: состояние панели и HAT после вывода кадра (при PURRGO_STAGE6_EINK_TEST = 1), для сравнения тока простоя:
 *   0  epd4g_power_off() + purrgo_hat_sleep_lines()          (по умолчанию, так в 6.2)
 *   1  epd4g_sleep() (deep sleep панели) + purrgo_hat_sleep_lines()
 *   2  epd4g_sleep() (deep sleep панели), линии HAT остаются «проснувшимися» (RST, CS, DC = High, SPI1 включён)
 *   3  epd4g_power_off(), линии HAT остаются «проснувшимися»
 * Во всех вариантах картинка на панели остаётся.
 */
#ifndef PURRGO_STAGE6_EINK_SLEEP
#define PURRGO_STAGE6_EINK_SLEEP 0
#endif

void purrgo_eink_selftest(void);

#endif /* PURRGO_EINK_SELFTEST_H */
