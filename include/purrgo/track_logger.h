#ifndef PURRGO_TRACK_LOGGER_H
#define PURRGO_TRACK_LOGGER_H

#include "purrgo/gnss_types.h"
#include "purrgo/fs_hal.h"

typedef enum {
    LOGGER_STATE_IDLE,
    LOGGER_STATE_RECORDING,
    LOGGER_STATE_ERROR
} track_logger_state_t;

#define TRACK_RAM_MAX_POINTS 1024 //можно больше - если RAM будет с избытком

typedef struct {
    int32_t lat_1e7;
    int32_t lon_1e7;
} track_point_t;

// Режимы записи трека. Точка пишется при заметном изменении трека (отклонение от
// продолжения последнего отрезка, разворот, предельная длина хорды) или по таймауту;
// прямой участок с постоянным курсом точками не покрывается (см. track_logger.c).
typedef enum {
    LOGGER_MODE_STANDARD = 0,   // отклонение >= 5 м, шаг >= 5 м, хорда <= 250 м, таймаут 5 минут
    LOGGER_MODE_EXPEDITION = 1, // отклонение >= 10 м, шаг >= 10 м, хорда <= 1 км, таймаут 15 минут
    LOGGER_MODE_OFF = 2
} track_logger_mode_t;

// Установка режима (можно вызывать на лету из меню настроек)
void purrgo_logger_set_mode(track_logger_mode_t mode);
track_logger_mode_t purrgo_logger_get_mode(void);

/*
 * Колбэк "начат новый трек": вызывается, когда создан новый GPX-файл (первый старт,
 * смена суток). Повторное открытие того же файла после сбоя записи его не вызывает.
 * Приложение использует его, чтобы обнулить дистанцию трека (UBX-NAV-RESETODO).
 * NULL - снять колбэк. Переживает purrgo_logger_reset().
 */
typedef void (*purrgo_logger_new_track_cb_t)(void);
void purrgo_logger_set_new_track_callback(purrgo_logger_new_track_cb_t cb);

/*
 * Имя файла и время точек берутся из полей даты/времени решения, поэтому вызывающий передаёт только
 * решения с time_valid (приложение: track_logger_service() в app_fsm.c). Сам логгер time_valid не
 * проверяет - поля при time_valid = false могут быть нулями или чужой датой.
 */
/*
 * Режим трекера: файл трека открыт только на время записи. После каждого обращения к карте (сброс буфера GPX,
 * синхронизация) файл закрывается и вызывается purrgo_fs_idle_hint() - платформа может сразу отключить питание
 * SD. Точки между записями копятся в буфере в RAM, следующая запись (буфер полон или срок синхронизации)
 * открывает файл на дозапись. Состояние логгера и RAM-трек не меняются. false - обычный режим: файл открыт всё время
 * записи (при выключении режима закрытый файл открывается снова). Сбрасывается purrgo_logger_reset().
 */
void purrgo_logger_set_release_between_writes(bool enable);

bool purrgo_logger_start(const purrgo_gnss_solution_t* first_fix);
bool purrgo_logger_add_point(const purrgo_gnss_solution_t* fix);
void purrgo_logger_stop(void);

/*
 * Остановка записи без потери RAM-трека (для экрана): футер GPX и закрытие
 * файла, состояние IDLE. Используется при низком напряжении питания, когда
 * карту нужно оставить в покое, а положение и трек на экране - сохранить.
 */
void purrgo_logger_suspend(void);

/*
 * Полный сброс состояния логгера (для юнит-тестов и повторной инициализации):
 * режим STANDARD, состояние IDLE, RAM-трек и счётчики очищены. В отличие от
 * purrgo_logger_stop() футер GPX не пишется: открытый файл только закрывается.
 */
void purrgo_logger_reset(void);
const char* purrgo_logger_get_active_filename(void);
track_logger_state_t purrgo_logger_get_state(void);

size_t purrgo_logger_get_track_point_count(void);

/**
 * Порядковый номер последней добавленной точки RAM-трека: монотонный счётчик
 * всех точек, попавших в трек. Очистка буфера (новая сессия, stop, reset) его
 * не сбрасывает. Разность двух значений - сколько точек добавилось между
 * вызовами; по ней отрисовка трека понимает, какие отрезки ещё не нарисованы.
 */
uint32_t purrgo_logger_get_track_serial(void);

/**
 * Reads one track point by chronological index.
 * index == 0 means the oldest currently retained point.
 * Increasing index returns progressively newer points.
 * The valid range is 0 .. ram_track_count - 1.
 * Return true and copy the point into out_point when valid.
 * Return false for a NULL output pointer or an index outside the currently retained range.
 */
bool purrgo_logger_get_track_point(size_t index, track_point_t *out_point);

bool purrgo_logger_get_last_two_points(
    track_point_t *previous,
    track_point_t *last
);

/*
 * Итоги записи текущего трека (GPX-файла) для экрана трекера. Отсчёт начинается с создания файла (первый старт,
 * смена суток); продолжение того же файла после сбоя записи и остановка логгера итоги не сбрасывают, их
 * обнуляет только новый файл и purrgo_logger_reset().
 */
typedef struct {
    uint32_t points;        /* записанных точек (принятых фильтром и переданных в буфер GPX) */
    uint32_t distance_m;    /* сумма длин отрезков между записанными точками, м (по хордам: кривые чуть короче) */
    bool last_valid;        /* точка записана (поля last_* достоверны) */
    uint8_t last_day;       /* время последней записанной точки по часовому поясу пользователя */
    uint8_t last_month;
    uint8_t last_hours;
    uint8_t last_minutes;
    bool storage_full;      /* логгер в ERROR, потому что на карте нет места (а не из-за ошибки обмена) */
} purrgo_logger_stats_t;

void purrgo_logger_get_stats(purrgo_logger_stats_t *out);

track_logger_state_t purrgo_logger_get_state(void);

#endif // PURRGO_TRACK_LOGGER_H