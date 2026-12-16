#ifndef PURRGO_HW_HEALTH_H
#define PURRGO_HW_HEALTH_H

/*
 * Состояние узлов: от отдельного сбоя (hw_fault.h) к решению "узел неисправен" (DEAD).
 *
 * purrgo_hw_fault() фиксирует сбой и один раз за эпизод подаёт сигнал, а повторы SD, GNSS и E-Ink
 * (перемонтирование, перезапуск по EN, повтор обновления панели) идут своим чередом. Этот модуль
 * смотрит на поток сбоев и решает, когда повторы пора прекратить: узел отключается, прибор
 * переходит в режим, который без него ещё работает (docs/fault-handling.md).
 *
 * Узлы: SD, GNSS, DISPLAY (первые три purrgo_hw_t). Остальные (BATTERY, SYSTEM) не отключаются.
 *
 *   OK      узел работает или сбой ещё не признан неисправностью;
 *   DEAD    узел признан неисправным и отключён (purrgo_platform_node_disable());
 *   PROBING пробное включение отключённого узла: считается исправным, но при первом же сбое или
 *           молчании до таймаута узел снова DEAD, без звука.
 *
 * Узел становится DEAD, если выполнено любое условие (пороги по узлам - в hw_health.c):
 *   - в окне T набралось не меньше N сообщений о сбое (в том числе повторы после "выздоровлений");
 *   - эпизод сбоя (сообщение без последующего purrgo_hw_fault_clear()) длится дольше D.
 * Пока запись остановлена по питанию (supply.c), сбои не засчитываются: это разряд батареи, а не отказ.
 *
 * Отключённые SD и GNSS пробуются раз в PURRGO_HW_RECOVER_PERIOD_MS (10 минут). Успех пробы - узел
 * сообщил, что исправен (purrgo_hw_fault_clear()). Дисплей не восстанавливается до перезапуска
 * прибора (выключатель батарей).
 *
 * Время передаётся параметром: модуль от системного времени не зависит.
 */

#include <stdbool.h>
#include <stdint.h>
#include "purrgo/hw_fault.h"

/* Узлы под наблюдением: purrgo_hw_t от 0 до PURRGO_HEALTH_NODES - 1 (SD, GNSS, DISPLAY). */
#define PURRGO_HEALTH_NODES 3u

/* Как часто пробовать вернуть отключённые SD и GNSS, мс. */
#ifndef PURRGO_HW_RECOVER_PERIOD_MS
#define PURRGO_HW_RECOVER_PERIOD_MS 600000UL
#endif

typedef enum {
    PURRGO_HEALTH_OK = 0,
    PURRGO_HEALTH_DEAD,
    PURRGO_HEALTH_PROBING
} purrgo_health_t;

/* Режимы работы прибора и узлы, без которых они не работают. */
typedef enum {
    PURRGO_MODE_TRACKER = 0,   /* запись трека: GNSS + SD (дисплей не нужен) */
    PURRGO_MODE_NAV,           /* путевой компьютер, навигация: GNSS + дисплей (SD не нужна) */
    PURRGO_MODE_MAP_BOOK,      /* карты и книги: SD + дисплей (GNSS не нужен) */
    PURRGO_MODE_COUNT
} purrgo_hw_mode_t;

/* Что изменилось за вызов purrgo_hw_health_service(): битовые маски, бит n - узел purrgo_hw_t n. */
typedef struct {
    uint8_t died;            /* стал DEAD впервые (после OK): сигнал и отключение */
    uint8_t probe_started;   /* началась проба: узел надо включить (purrgo_platform_node_probe()) */
    uint8_t probe_failed;    /* проба не удалась: узел снова DEAD, отключить, без звука */
    uint8_t recovered;       /* проба удалась: узел снова OK */
} purrgo_hw_health_events_t;

/* Все узлы OK, счётчики сбоев запоминаются как исходные. Вызывать при старте и в тестах. */
void purrgo_hw_health_reset(uint32_t now_ms);

/*
 * Раз в такт главного цикла. supply_blocked - запись остановлена по питанию (purrgo_supply_storage_blocked()).
 * ev может быть NULL.
 */
void purrgo_hw_health_service(uint32_t now_ms, bool supply_blocked, purrgo_hw_health_events_t* ev);

purrgo_health_t purrgo_hw_health_state(purrgo_hw_t hw);

/* true, если узел отключён (состояние DEAD). BATTERY и SYSTEM - всегда false. */
bool purrgo_hw_dead(purrgo_hw_t hw);

/* Маска отключённых узлов (бит n - purrgo_hw_t n). */
uint8_t purrgo_hw_dead_mask(void);

/* Работает ли режим при текущем наборе исправных узлов. */
bool purrgo_hw_mode_available(purrgo_hw_mode_t mode);

/* false - не осталось ни одного режима: нужен полный останов. */
bool purrgo_hw_any_mode_available(void);

/*
 * Платформенные хуки (STM32: purrgostm32/App/Src/port/node_control.c; PC: заглушки).
 *
 * purrgo_platform_node_disable(): физически отключить узел и запретить любое его включение до пробы.
 *   SD: размонтировать и снять питание; GNSS: EN = Low, выводы UART в Hi-Z; DISPLAY: сон HAT, обновления
 *   панели больше не запускаются. Файлы трека ядро закрывает само до вызова (best effort).
 * purrgo_platform_node_probe(): снять запрет и включить узел (SD: питание и монтирование, блокирует
 *   на десятки - сотни мс; GNSS: включение с профилем навигации). Результат узел сообщает сам через
 *   purrgo_hw_fault() и purrgo_hw_fault_clear(). false - включить не удалось (проба считается проваленной).
 *   Для DISPLAY не вызывается.
 */
void purrgo_platform_node_disable(purrgo_hw_t hw);
bool purrgo_platform_node_probe(purrgo_hw_t hw);

#endif /* PURRGO_HW_HEALTH_H */
