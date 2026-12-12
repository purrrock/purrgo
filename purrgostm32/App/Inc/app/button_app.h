/*
 * Кнопки без приложения (диагностика, шаг 9.1.9): события K1..K4 только пишутся в лог ("BTN: K1 short").
 * Используется, когда приложение не запущено (PURRGO_APP_RUN = 0, app_main.h), то есть при диагностике этапов.
 *   -DPURRGO_STAGE9_BUTTON_TEST=0 (по умолчанию): комбинация K1+K4 выключена;
 *   =1: комбинация включена (через PURRGO_BTN_COMBO_HOLD_MS после нажатия последней кнопки в лог идёт "K1+K4 combo";
 *       K1 и K4 дают сначала свои LONG).
 * Управление меню - в приложении (app_main.h): режим 2 из шага 9.1.9 убран.
 */
#ifndef PURRGO_BUTTON_APP_H
#define PURRGO_BUTTON_APP_H

#include <stdbool.h>
#include <stdint.h>

#ifndef PURRGO_STAGE9_BUTTON_TEST
#define PURRGO_STAGE9_BUTTON_TEST 0
#endif

void purrgo_button_app_init(void);
void purrgo_button_app_poll(void);
bool purrgo_button_app_busy(void);
uint32_t purrgo_button_app_next_ms(void);

#endif /* PURRGO_BUTTON_APP_H */
