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
 * Глубокий сон панели (epd4g_sleep()) здесь не используется: варианты сна сравниваются в шаге 6.3.
 */
#ifndef PURRGO_EINK_SELFTEST_H
#define PURRGO_EINK_SELFTEST_H

#ifndef PURRGO_STAGE6_EINK_TEST
#define PURRGO_STAGE6_EINK_TEST 0
#endif

void purrgo_eink_selftest(void);

#endif /* PURRGO_EINK_SELFTEST_H */
