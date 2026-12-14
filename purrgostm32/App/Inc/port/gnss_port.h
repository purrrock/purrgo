/*
 * Шаг 9.1.12: GNSS на STM32: LPUART1 + LPDMA1 (кольцо в SRAM4) за интерфейсом ядра purrgo/gnss_io.h. Здесь - то, что
 * нужно главному циклу сверх него.
 *
 * Приём идёт без ядра и в Stop 2: ядро LPUART1 на HSI16 (запрашивается по необходимости), автономный режим. Пока GNSS
 * включён, главный цикл обязан забирать байты не реже PURRGO_GNSS_IO_POLL_MS.
 */
#ifndef PURRGO_GNSS_PORT_H
#define PURRGO_GNSS_PORT_H

#include <stdbool.h>
#include <stdint.h>

#include "purrgo/gnss_io.h"

/* Наибольший период разбора кольца, мс (проверен на шаге 7.3; 2048 байт при 38400 бод - 533 мс). */
#ifndef PURRGO_GNSS_IO_POLL_MS
#define PURRGO_GNSS_IO_POLL_MS 250U
#endif

/* Шаг 9.1.19: шторм ошибок UART: столько ошибок приёма за окно - сообщение об отказе (gnss_link.h о молчании модуля). */
#ifndef PURRGO_GNSS_ERR_STORM_N
#define PURRGO_GNSS_ERR_STORM_N 10U
#endif
#ifndef PURRGO_GNSS_ERR_STORM_WINDOW_MS
#define PURRGO_GNSS_ERR_STORM_WINDOW_MS 10000U
#endif

typedef struct
{
  uint32_t bytes;       /* принято с включения */
  uint32_t lost;        /* затёрто в кольце до разбора */
  uint32_t errors;      /* ошибки UART (приём перезапускался) */
} purrgo_gnss_io_stats_t;

/* Раз в проход главного цикла, после разбора байтов: настройка приёмника, перезапуск приёма после ошибки. */
void purrgo_gnss_io_service(uint32_t now_ms);

/* Через сколько мс нужен следующий проход (UINT32_MAX - GNSS выключен). */
uint32_t purrgo_gnss_io_next_ms(uint32_t now_ms);

/*
 * Под PRIMASK перед Stop 2: false - сейчас нельзя (приём стоит после ошибки, нужен проход цикла). GNSS выключен - true.
 */
bool purrgo_gnss_io_stop_ready(void);

void purrgo_gnss_io_stats(purrgo_gnss_io_stats_t *out);

/*
 * Шаг 9.1.19: запрет включения GNSS (модуль признан неисправным, purrgo/hw_health.h). Пока запрет стоит, purrgo_gnss_power_on()
 * и purrgo_gnss_restart_profile() ничего не включают: ни читалка, ни трекер не подадут питание неисправному модулю. Само
 * выключение делает вызывающий (port/node_control.c). Снимается пробой.
 */
void purrgo_gnss_set_disabled(bool disabled);
bool purrgo_gnss_is_disabled(void);

/* Строка в лог: режимы PA2/PA3 и тактирование LPUART1/LPDMA1. */
void purrgo_gnss_io_log_state(void);

#endif /* PURRGO_GNSS_PORT_H */
