/*
 * Линии E-Ink HAT в состоянии сна и SPI1. Этап 6 плана (Plan.md); перенесено из старого проекта
 * (stm32/port/display/hat_power.c), пока только сон линий (шаг 6.1), пробуждение появится в шаге 6.2.
 *
 * Состояние сна (HAT гаснет, когда RST = 0, а все остальные линии в 0 или в analog):
 *   RST (PB9) = Low, SPI1 выключен (HAL_SPI_DeInit: тактирование отключено), SCK (PA5), MOSI (PA7), DC (PB8), CS (PB7)
 *   выходами в Low, BUSY (PB2) в Analog.
 * Правило: пока RST = 0, ни одна линия не должна быть в 1 (подпитка HAT через защитные диоды, 4-6 мА). RST и линии не
 * переводить в analog / 0 мимо этих функций. SPI1 тактируется только от PCLK2 (правило 7, Plan.md).
 */
#ifndef PURRGO_HAT_POWER_H
#define PURRGO_HAT_POWER_H

#include <stdbool.h>

/*
 * Усыпить HAT. Порядок: RST = Low; SPI1 выключен (SCK и MOSI -> analog); SCK, MOSI, DC, CS = Low; BUSY в Analog.
 * Повторный вызов безвреден. При старте вызывается после MX_SPI1_Init() (main.c).
 */
void purrgo_hat_sleep_lines(void);

/* true между purrgo_hat_sleep_lines() и (будущим) пробуждением. */
bool purrgo_hat_asleep(void);

/* Одна строка в лог: режимы и уровни выводов HAT (ожидается out/0 для RST, SCK, MOSI, DC, CS и an для BUSY, SPI1=off). */
void purrgo_hat_log_pins(void);

#endif /* PURRGO_HAT_POWER_H */
