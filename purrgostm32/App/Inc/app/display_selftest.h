/*
 * Шаг 9.1.7: проверка display_hal на плате (диагностика, по умолчанию выключена).
 *
 * -DPURRGO_STAGE9_DISPLAY_TEST=1: при старте purrgo_display_selftest()
 *   1. purrgo_display_init(), gfx_init() графическим ядром, загрузочный баннер ядра (purrgo_boot_banner_render()),
 *      display_set_mode(GRAY4), display_refresh(); блокирующее ожидание, в лог время init и кадра;
 *   2. возврат: главный цикл сам продвигает драйвер (purrgo_display_poll()), панель простаивает, аналог выключается
 *      (500 мс), через PURRGO_EINK_SLEEP_AFTER_MS HAT засыпает (в логе "E-Ink: HAT sleep (idle)"); ток после этого - 0.27 мА.
 * =2: после баннера ещё три кадра (тестовые полосы четырёх уровней серого с рамкой, их видно в 4 gray, а в 1 bit серые
 *   полосы чёрные): 1 bit (смена режима - полное обновление), через display_refresh_region() + display_flush(), затем
 *   снова 4 gray, затем display_sleep() (блокирующее, в лог режимы выводов HAT). Каждый кадр - время и результат.
 * Сборка: cmake --preset Release "-DCMAKE_C_FLAGS=-DPURRGO_STAGE9_DISPLAY_TEST=2"
 * Убрать вместе с остальными проверками в шаге 9.1.19.
 */
#ifndef PURRGO_DISPLAY_SELFTEST_H
#define PURRGO_DISPLAY_SELFTEST_H

#ifndef PURRGO_STAGE9_DISPLAY_TEST
#define PURRGO_STAGE9_DISPLAY_TEST 0
#endif

#if PURRGO_STAGE9_DISPLAY_TEST
void purrgo_display_selftest(void);
#else
#define purrgo_display_selftest() ((void)0)
#endif

#endif /* PURRGO_DISPLAY_SELFTEST_H */
