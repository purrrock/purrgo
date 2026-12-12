/*
 * Шаг 9.1.10: главный цикл приложения (ядро purrgo_core) и его вклад в менеджер сна.
 *
 * Модуль не владеет самим сном: Stop 2 / Sleep и будильник остаются в main.c, где собраны все сроки (SD, лог, дисплей, IWDG,
 * диагностика этапов). Модуль отвечает за свою часть:
 *   purrgo_app_main_init()   один раз при старте: дисплей, графика, загрузочный баннер, purrgo_app_init() (конфигурация
 *                            читается с SD), кнопки;
 *   purrgo_app_main_poll()   каждый проход главного цикла: purrgo_app_tick(), кнопки -> purrgo_app_handle_button(),
 *                            перерисовка по purrgo_app_ui_needs_render(); 80 МГц (purrgo_clock_fast()) только на время кадра;
 *   purrgo_app_main_busy()   есть работа прямо сейчас (события кнопок, созревший кадр при свободном дисплее): спать нельзя;
 *   purrgo_app_main_next_ms() через сколько мс приложению нужен следующий проход;
 *   purrgo_app_main_stop2_allowed() можно ли уйти в Stop 2 (иначе обычный Sleep).
 *
 * Срок сна приложения: PURRGO_APP_TICK_MS, пока ядро в покое (по этому периоду оно получает purrgo_app_tick(): монитор
 * батареи, отложенная перерисовка, часы, запись позиции чтения), и PURRGO_APP_BUSY_POLL_MS, пока ядро занято (созревший
 * кадр ждёт дисплей, поиск, пауза после неудачного кадра): тогда спать глубоко нельзя (purrgo_app_deep_sleep_allowed()).
 * К срокам добавляются сроки кнопок (debounce, LONG).
 *
 * GNSS, звук, батарея и выключение пока заглушки (port/platform_stubs.c, шаги 9.1.12-9.1.17).
 *
 * PURRGO_APP_RUN: приложение запускается, если не включена диагностика этапов, которой нужен дисплей, SD или GNSS для
 * себя (PURRGO_STAGE4_GNSS_ON_S, _STAGE5_SD_TEST, _STAGE6_EINK_TEST, _STAGE9_FS_TEST, _STAGE9_DISPLAY_TEST). Принудительно:
 * -DPURRGO_APP_RUN=0 или =1. Без приложения кнопки только пишутся в лог (button_app.h).
 */
#ifndef PURRGO_APP_MAIN_H
#define PURRGO_APP_MAIN_H

#include <stdbool.h>
#include <stdint.h>

/* Самый долгий сон при покое ядра, мс: период purrgo_app_tick(). Меньше половины таймаута IWDG (watchdog.h) с запасом. */
#ifndef PURRGO_APP_TICK_MS
#define PURRGO_APP_TICK_MS 5000U
#endif

/* Период проходов, пока ядро занято, мс (обычный Sleep, не Stop 2). */
#ifndef PURRGO_APP_BUSY_POLL_MS
#define PURRGO_APP_BUSY_POLL_MS 20U
#endif

/* Stop 2 вместо Sleep на ожидание дисплея короче этого срока не оправдан: выход из Stop 2 дороже, чем Sleep на пару мс. */
#ifndef PURRGO_APP_STOP2_MIN_MS
#define PURRGO_APP_STOP2_MIN_MS 5U
#endif

/* 1 - показать загрузочный баннер (PURRGO_BOOT_BANNER_MS) перед первым кадром. */
#ifndef PURRGO_APP_BOOT_BANNER
#define PURRGO_APP_BOOT_BANNER 1
#endif

void purrgo_app_main_init(void);
void purrgo_app_main_poll(void);
bool purrgo_app_main_busy(void);
uint32_t purrgo_app_main_next_ms(void);
bool purrgo_app_main_stop2_allowed(void);

#endif /* PURRGO_APP_MAIN_H */
