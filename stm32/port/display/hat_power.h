#ifndef PURRGO_HAT_POWER_H
#define PURRGO_HAT_POWER_H

#include <stdbool.h>

/*
 * Сон HAT дисплея (Waveshare 2.7" e-Paper HAT V2): около 0,3 мА вместо ~1,9 мА. HAT гаснет, когда RST = 0,
 * а все остальные линии в 0 или в analog. Картинка на панели остаётся (бистабильный экран), RAM контроллера
 * теряется: после пробуждения панель нужно инициализировать заново (4 gray: epd4g_start_init(), 1 bit:
 * epd4g_start_bw_restore()); это делает display_eink.c.
 *
 * Здесь только линии и SPI1, без ожиданий: сама панель и её питание - библиотека epd4g. Источник идеи и замеры:
 * pwr_hat_sleep()/pwr_hat_wake() в https://github.com/purrrock/eink_part_refresh (Docs/DISPLAY_POWER.md).
 *
 * Правило: пока RST = 0, ни одна линия не должна быть в 1 (подпитка HAT через защитные диоды, 4-6 мА).
 *
 * Правило: purrgo_hat_sleep_lines() вызывается только когда аналог панели выключен: после epd4g_power_off() или,
 * если операция была оборвана (epd4g_abort()) и библиотека о состоянии аналога не знает, после
 * epd4g_force_power_off() (display_eink.c: panel_abort(), s_analog_unsure). Ни RST, ни линии не переводить
 * в analog / 0 и HAT не обесточивать мимо этих функций.
 */

/*
 * Усыпить HAT. Аналог панели уже выключен (epd4g_power_off() завершён), задание библиотеки не выполняется.
 * Порядок: RST = 0; SPI1 выключен (SCK, MOSI -> analog -> 0); DC, CS = 0; BUSY в analog. Повторный вызов безвреден.
 */
void purrgo_hat_sleep_lines(void);

/*
 * Вернуть линии: CS, RST, DC = 1, SPI1 включён с прежним делителем, BUSY - вход. Панель после этого не
 * инициализирована: первой командой библиотеки должен быть init/restore (они сами делают аппаратный сброс).
 * Если HAT не спал, ничего не делает.
 */
void purrgo_hat_wake_lines(void);

/* true между purrgo_hat_sleep_lines() и purrgo_hat_wake_lines(). */
bool purrgo_hat_asleep(void);

#endif /* PURRGO_HAT_POWER_H */
