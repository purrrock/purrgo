/*
 * Шаг 9.1.9: кнопки в главном цикле и проверка управления меню на плате (диагностика, по умолчанию режим 0).
 *
 * purrgo_button_app_poll() вызывается на каждом проходе главного цикла: разбирает кнопки (drv/buttons.h) и обрабатывает события.
 *   -DPURRGO_STAGE9_BUTTON_TEST=0 (по умолчанию): события только в лог ("BTN: K1 short"), комбинация K1+K4 выключена.
 *   =1: то же, комбинация K1+K4 включена (как в режиме трекера с выключенным экраном: через PURRGO_BTN_COMBO_HOLD_MS после
 *       нажатия последней кнопки в лог идёт "K1+K4 combo"); K1 и K4 дают сначала свои LONG.
 *   =2: события идут в конечный автомат ядра (purrgo_app_handle_button()), экран перерисовывается по требованию ядра
 *       (purrgo_app_ui_needs_render() + purrgo_app_ui_render()): меню управляется. Главного цикла ядра ещё нет (шаг 9.1.10):
 *       purrgo_app_tick() не вызывается, GNSS выключен, звук, батарея и выключение - заглушки (port/platform_stubs.c).
 *       Ожидается (раскладка - ui/app_keymap.c): первый кадр - карта (K1..K4 - панорамирование, долгие K1/K2 - масштаб);
 *       K4 долго - путевой компьютер, затем K4 - главное меню; в меню K1/K2 - вверх/вниз, K3 - выбор, K4 - назад.
 *       После перерисовки и простоя - сон HAT, ток 0.27 мА.
 * Сборка: cmake --preset Release "-DCMAKE_C_FLAGS=-DPURRGO_STAGE9_BUTTON_TEST=2"
 * Режим 2 и флаг убрать в шаге 9.1.10 (главный цикл ядра), остальное остаётся.
 */
#ifndef PURRGO_BUTTON_APP_H
#define PURRGO_BUTTON_APP_H

#include <stdbool.h>
#include <stdint.h>

#ifndef PURRGO_STAGE9_BUTTON_TEST
#define PURRGO_STAGE9_BUTTON_TEST 0
#endif

/* Один раз при старте, после инициализации дисплея. */
void purrgo_button_app_init(void);

/* Каждый проход главного цикла. */
void purrgo_button_app_poll(void);

/* true - есть работа прямо сейчас (события, ожидающая перерисовка): спать нельзя. Вызывать при взведённом PRIMASK. */
bool purrgo_button_app_busy(void);

/* Через сколько мс нужен следующий проход (UINT32_MAX - по прерыванию). */
uint32_t purrgo_button_app_next_ms(void);

#endif /* PURRGO_BUTTON_APP_H */
