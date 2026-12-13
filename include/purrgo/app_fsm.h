//file: include/purrgo/app_fsm.h
#ifndef PURRGO_APP_FSM_H
#define PURRGO_APP_FSM_H

#include "purrgo/gnss_types.h"
#include "purrgo/map_types.h"
#include <stdbool.h>
#include <stdint.h>

/*
 * Конечный автомат (FSM) приложения. 
 * Реализует классический циклический интерфейс (Garmin eTrex).
 * Переход между основными экранами (MAP -> TRIP_COMPUTER -> MENU_MAIN)
 * осуществляется кнопкой K4: долгое нажатие на карте, любое на путевом компьютере
 * (оба дают PURRGO_ACTION_MENU, см. ui/app_keymap.c).
 */
typedef enum {
    APP_STATE_MAP,            // Стартовая страница: Карта (viewport) + Status Bar (сверху) + Панель данных (снизу)
    APP_STATE_TRIP_COMPUTER,  // Маршрутный компьютер: Сетка полей (Data fields) с навигационной статистикой
    APP_STATE_MENU_MAIN,      // Главное меню устройства (см. menu_main.c): действия - вход в CONFIG, выключение, трекер, маршрут, трек, цель, поиск, книги
    APP_STATE_MENU_CONFIG,    // Подменю CONFIG (см. menu_config.c): настройки устройства, карты и логов
    APP_STATE_MENU_DIR_SELECT, // Подсостояние: Файловый браузер для выбора каталога с векторными картами
    APP_STATE_MENU_MAP_LAYERS, // Подсостояние: Экран настройки видимости слоев карты
    APP_STATE_MENU_ROUTE_SELECT, // Подсостояние: Выбор GPX-файла маршрута из каталога ROUTES
    APP_STATE_MENU_WPT_SELECT, // Подсостояние: Выбор цели навигации (Waypoint): снять, HERE, центр карты, точки из GPX
    APP_STATE_MENU_POI_CATEGORY, // Подсостояние: Поиск объектов (SEARCH) - выбор категории (см. menu_poi.c)
    APP_STATE_MENU_POI_RESULTS,  // Подсостояние: Поиск объектов - ближайшие объекты категории (идёт поиск, затем список)
    APP_STATE_SEARCH,         // Умный поиск объектов карты: ввод запроса и список ближайших (см. search_screen.h)
    APP_STATE_BOOK_LIST,      // Читалка: список книг из каталога BOOKS (GNSS и запись трека выключены)
    APP_STATE_BOOK_READ,      // Читалка: страница книги, 1-bit (см. book_reader.h)
    APP_STATE_BOOK_SEARCH_INPUT, // Читалка: экранная клавиатура для ввода строки поиска по книге
    APP_STATE_TRACKER_SCREEN_OFF, // Трекер с отключённым дисплеем: запись трека как в EXPEDITION, экран раз в 5 минут (итоги записи, сбои);
                                 // выход - одновременное нажатие K1 и K4 (PURRGO_BTN_COMBO_K1_K4).
                                 // Если дисплей неисправен (hw_health.h), прибор входит в этот режим сам, K1+K4 выключает прибор.
    APP_STATE_FAULT_HALT         // Полный останов: неисправных узлов столько, что ни один режим не работает
                                 // (hw_health.h). Всё отключено, кнопки не действуют, раз в 10 минут пробуются SD и GNSS
} purrgo_state_t;

// Аппаратные кнопки устройства
typedef enum {
    PURRGO_ACTION_UP,
    PURRGO_ACTION_DOWN,
    PURRGO_ACTION_LEFT,
    PURRGO_ACTION_RIGHT,
    PURRGO_ACTION_PLUS,
    PURRGO_ACTION_MINUS,
    PURRGO_ACTION_MENU,
    PURRGO_ACTION_OK,
    /*
     * Долгое нажатие выбора. Приходит только на экранах, где оно отличается от короткого
     * (список результатов поиска: короткое - показать на карте, долгое - сделать целью);
     * на остальных экранах оба нажатия дают PURRGO_ACTION_OK (ui/app_keymap.c).
     */
    PURRGO_ACTION_OK_LONG,
    PURRGO_ACTION_NONE
} purrgo_action_t;

typedef enum {
    PURRGO_BTN_KEY1_SHORT,
    PURRGO_BTN_KEY2_SHORT,
    PURRGO_BTN_KEY3_SHORT,
    PURRGO_BTN_KEY4_SHORT,
    PURRGO_BTN_KEY1_LONG,
    PURRGO_BTN_KEY2_LONG,
    PURRGO_BTN_KEY3_LONG,
    PURRGO_BTN_KEY4_LONG,
    /*
     * Одновременное удержание K1 и K4. Формирует только платформенный драйвер
     * кнопок и только в режиме APP_STATE_TRACKER_SCREEN_OFF (выход из режима);
     * в остальных состояниях FSM это событие игнорирует.
     */
    PURRGO_BTN_COMBO_K1_K4
} purrgo_btn_t;

#define PURRGO_BTN_LONG_PRESS_MS 500

/*
 * Сколько K1 и K4 должны удерживаться вместе (от нажатия последней из них),
 * чтобы выйти из режима трекера с отключённым дисплеем. Небольшая выдержка
 * защищает от случайного выхода в кармане/рюкзаке; 0 - выход сразу после
 * антидребезга.
 */
#ifndef PURRGO_BTN_COMBO_HOLD_MS
#define PURRGO_BTN_COMBO_HOLD_MS 1000   /* только старая прошивка /stm32 */
#endif

/* purrgostm32: выход из трекера - K4 не позже этого времени после нажатия K1 (или одновременно). */
#ifndef PURRGO_BTN_COMBO_SEQ_MS
#define PURRGO_BTN_COMBO_SEQ_MS 1000
#endif

// Инициализация конечного автомата
void purrgo_app_init(void);

// Обработчик нажатий кнопок (вызывается из ISR или потока опроса GPIO)
void purrgo_app_handle_button(purrgo_btn_t button);

#include "purrgo/sun.h"

// Основной цикл обновления логики
// (Оставлен для обратной совместимости, если используется напрямую)
void purrgo_app_update(const purrgo_gnss_solution_t* current_fix);

// Передача байта из потока GNSS в парсер конечного автомата
void purrgo_app_feed_gnss_byte(uint8_t byte);

// Главный тик приложения (обновление состояния и солнце)
void purrgo_app_tick(uint32_t current_time_ms);

// Геттеры для состояния GNSS и Солнца
const purrgo_gnss_solution_t* purrgo_app_get_gnss_solution(void);

/*
 * Последняя позиция, по которой был действующий фикс GNSS с момента включения (фикс мог
 * пропасть). false - фикса с включения не было. Нужна поиску объектов: без фикса расстояния
 * считаются от неё, а при её отсутствии - от центра карты.
 */
bool purrgo_app_get_last_position(int32_t* lat_1e7, int32_t* lon_1e7);

/*
 * Решение приёмника (UTC, с датой и временем) в момент последнего действующего фикса с включения прибора:
 * экран трекера показывает по нему LAST FIX. Применять часовой пояс (purrgo_time_apply_timezone()) должен
 * вызывающий. false - фикса с достоверным временем ещё не было.
 */
bool purrgo_app_get_last_fix_time(purrgo_gnss_solution_t* utc);
const purrgo_sun_info_t* purrgo_app_get_sun_info(void);

// Уведомление конечного автомата о том, что маркер был успешно отрисован
void purrgo_app_notify_marker_rendered(const purrgo_gnss_solution_t* rendered_fix);

// Получение текущего состояния для слоя диспетчеризации отрисовки (gfx_renderer)
purrgo_state_t purrgo_app_get_state(void);

/*
 * true, пока включён режим трекера с отключённым дисплеем. Платформенный драйвер
 * кнопок формирует PURRGO_BTN_COMBO_K1_K4 только в этом режиме.
 */
bool purrgo_app_tracker_mode_active(void);

/*
 * true, пока приёмник в навигации (карта, путевой компьютер, меню) переведён на цикл по EN из-за долгого отсутствия фикса
 * (PURRGO_GNSS_NAP_AFTER_S). Выход - любая кнопка или принятый фикс.
 */
bool purrgo_app_gnss_napping(void);

/* true, если приёмник выключается между решениями (трекер или засып навигации): данные каждую секунду не ждать. */
bool purrgo_app_gnss_gaps_expected(void);

/*
 * true, если приложение в покое и платформа может уйти в глубокий сон (Stop 2) до кнопки, данных
 * GNSS или ближайшего периодического тика: нет ожидающей перерисовки, паузы после неудачного рендера
 * и поиска по книге. Верно для любого экрана (читалка, карта, меню, трекер). Остальные условия
 * (дисплей, кнопки, вход GNSS) проверяет платформа.
 */
bool purrgo_app_deep_sleep_allowed(uint32_t now_ms);

/*
 * Кадр с предупреждением о сбое (режим трекера при неисправном дисплее, полный останов) ядро просит
 * нарисовать один раз; после этого перерисовок нет. purrgo_app_ui_render() вызывает это после
 * такого кадра. Без вызова ядро продолжало бы просить кадр у неисправного дисплея.
 */
void purrgo_app_ui_fault_frame_done(void);

/* purrgo_map_scale_t определён в map_types.h */

/*
 * Перерисовка UI.
 *
 * Единственный владелец флагов - ядро; платформенный цикл только спрашивает
 * purrgo_app_ui_needs_render() и вызывает purrgo_app_ui_render(), ничего
 * не сбрасывая сам:
 *   - UI_DIRTY_SCREEN (общий флаг, purrgo/ui/ui_dirty.h) забирает
 *     purrgo_app_ui_render() в начале прохода;
 *   - UI_DIRTY_MAP (полная перерисовка карты) сбрасывает ui_render_map() только
 *     после успешной отрисовки; при неудаче проход повторяется через
 *     purrgo_app_ui_defer_render() ограниченное число раз.
 */
bool purrgo_app_ui_needs_render(uint32_t now_ms);

// Не начинать новый проход отрисовки раньше, чем через delay_ms (повтор после неудачи).
void purrgo_app_ui_defer_render(uint32_t delay_ms);


#endif // PURRGO_APP_FSM_H