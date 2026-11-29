#ifndef PURRGO_TRACKER_STATUS_H
#define PURRGO_TRACKER_STATUS_H

/*
 * Состояние режима трекера для экрана: идёт ли запись трека и исправен ли GNSS.
 *
 * Чистая функция без обращений к железу: вызывающий (экран трекера в app_ui.c) собирает входные данные из логгера,
 * монитора сбоев (purrgo/hw_fault.h), контроля питания и решения приёмника, а текст строк берётся отсюда же, чтобы
 * их проверял host-тест (tests/host/test_tracker_status.c).
 *
 * Запись (purrgo_tracker_rec_status): сбои перечислены по убыванию важности, показывается первый подходящий.
 *   LOW_POWER  запись на SD остановлена по низкому напряжению питания (purrgo/supply.h);
 *   SD_FULL    на карте нет места (логгер в ERROR после короткой записи, purrgo_fs_write_no_space());
 *   SD_ERROR   логгер в ERROR или карта в состоянии сбоя (PURRGO_HWF_SD): не пишется, идут повторные попытки;
 *   OFF        запись трека выключена в настройках;
 *   WAIT_FIX   запись пока не началась: нет первого фикса с достоверным временем;
 *   RECORDING  запись идёт.
 * GNSS (purrgo_tracker_gnss_status): FAULT - сбой модуля (нет данных, неверные данные, ошибки UART, PURRGO_HWF_GNSS),
 * NO_FIX - позиции нет, OK - позиция действует. Между точками модуль выключен по EN, но решение остаётся
 * действующим до таймаута, поэтому OK не означает, что модуль сейчас включён.
 */

#include <stdbool.h>
#include <stdint.h>

#include "purrgo/track_logger.h"

typedef struct {
    track_logger_mode_t logger_mode;
    track_logger_state_t logger_state;
    bool storage_full;        /* purrgo_logger_stats_t.storage_full */
    bool sd_fault;            /* purrgo_hw_fault_active(PURRGO_HWF_SD) */
    bool supply_blocked;      /* purrgo_supply_storage_blocked() */
    bool gnss_fault;          /* purrgo_hw_fault_active(PURRGO_HWF_GNSS) */
    bool gnss_fix;            /* у приёмника действующее решение с фиксом */
} purrgo_tracker_status_in_t;

typedef enum {
    PURRGO_TRACKER_REC_RECORDING = 0,
    PURRGO_TRACKER_REC_WAIT_FIX,
    PURRGO_TRACKER_REC_OFF,
    PURRGO_TRACKER_REC_SD_ERROR,
    PURRGO_TRACKER_REC_SD_FULL,
    PURRGO_TRACKER_REC_LOW_POWER
} purrgo_tracker_rec_t;

typedef enum {
    PURRGO_TRACKER_GNSS_OK = 0,
    PURRGO_TRACKER_GNSS_NO_FIX,
    PURRGO_TRACKER_GNSS_FAULT
} purrgo_tracker_gnss_t;

purrgo_tracker_rec_t purrgo_tracker_rec_status(const purrgo_tracker_status_in_t *in);
purrgo_tracker_gnss_t purrgo_tracker_gnss_status(const purrgo_tracker_status_in_t *in);

/* Не требует внимания: запись идёт или ждёт первый фикс, а GNSS исправен. */
bool purrgo_tracker_status_ok(const purrgo_tracker_status_in_t *in);

/* Тексты строк экрана (шрифт 6x8, не длиннее 18 символов, чтобы вместе с подписью уместиться в 29). */
const char *purrgo_tracker_rec_text(purrgo_tracker_rec_t status);
const char *purrgo_tracker_gnss_text(purrgo_tracker_gnss_t status);

#endif /* PURRGO_TRACKER_STATUS_H */
