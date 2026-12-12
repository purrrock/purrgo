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
 * Файлы слоёв карты остаются открытыми, пока их не закроет сама карта (смена каталога, поиск, выключение): вместе с ними
 * живёт кэш секторов. SD паркуется мягко (fs_hal.c): питание снимается через PURRGO_FS_PARK_TIMEOUT_MS простоя, файлы и кэш
 * сохраняются, кадр из кэша карту не будит, а промах кэша включает её на время чтения. Прежнее поведение (отпускать файлы
 * после простоя, кэш при этом теряется, следующий кадр заново открывает 12 файлов за ~0.5 с) включается
 * -DPURRGO_APP_MAP_RELEASE_MS=20000.
 *
 * Профилировка кадра: -DPURRGO_STAGE9_FRAME_PROFILE=1 (шаг 9.1.11) закрашивает свободное место под стеком при старте и после
 * каждого кадра пишет в лог (всегда, независимо от уровня PURRGO_LOG_LEVEL) время счёта кадра, счётчики SD (fs_stats.h) и
 * глубину стека: "Frame: state 3, 812 ms; fs: open 3 (210 ms), read 4000 (180000 B), miss 210 (1680 sect, 640 ms); stack:
 * used 5200 B, free 57000 B". Время кадра не включает обновление панели.
 *
 * Звук, батарея и выключение пока заглушки (port/platform_stubs.c, шаги 9.1.16-9.1.18).
 *
 * PURRGO_APP_RUN: приложение запускается, если не включена диагностика этапов, которой нужен дисплей, SD или GNSS для
 * себя (PURRGO_STAGE5_SD_TEST, _STAGE6_EINK_TEST, _STAGE9_FS_TEST, _STAGE9_DISPLAY_TEST). Принудительно:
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

/* 0 - не включать GNSS при старте (замер простоя). */
#ifndef PURRGO_APP_GNSS
#define PURRGO_APP_GNSS 1
#endif

/* 1 - показать загрузочный баннер (PURRGO_BOOT_BANNER_MS) перед первым кадром. */
#ifndef PURRGO_APP_BOOT_BANNER
#define PURRGO_APP_BOOT_BANNER 1
#endif

/* Через сколько мс без кадров отпускать файлы слоёв карты (purrgo_map_release_idle()); 0 - не отпускать. */
#ifndef PURRGO_APP_MAP_RELEASE_MS
#define PURRGO_APP_MAP_RELEASE_MS 0U
#endif

/* 1 - после каждого кадра строка профилировки в лог (счётчики SD, стек). Только для замеров. */
#ifndef PURRGO_STAGE9_FRAME_PROFILE
#define PURRGO_STAGE9_FRAME_PROFILE 0
#endif

void purrgo_app_main_init(void);
void purrgo_app_main_poll(void);
bool purrgo_app_main_busy(void);
uint32_t purrgo_app_main_next_ms(void);
bool purrgo_app_main_stop2_allowed(void);

#endif /* PURRGO_APP_MAIN_H */
