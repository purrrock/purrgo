/*
 * Шаг 9.1.19: контроль связи с GNSS-модулем: когда сообщать об отказе (purrgo_hw_fault(PURRGO_HWF_GNSS)) и когда о том,
 * что модуль жив (purrgo_hw_fault_clear()). Без HAL: время и счётчики приходят параметрами, host-тест
 * tests/gnss_link_test.c. Заменяет gnss_monitor.c старого проекта (old-stm32-final:stm32/port/gnss).
 *
 * Модуль включён (purrgo_gnss_link_start()), дальше на каждом проходе purrgo_gnss_link_poll() получает число байт,
 * принятых с включения, и признак heard (из gnss_session: пришло начало NMEA или кадра UBX). Каждое событие
 * возвращается один раз:
 *   ALIVE      модуль заговорил (heard) или заговорил снова после STOPPED: эпизод отказа закончен;
 *   NO_DATA    с включения прошло PURRGO_GNSS_LINK_NO_DATA_MS, а байтов нет (обрыв линий, нет питания модуля);
 *   NOT_VALID  байты есть, но за PURRGO_GNSS_LINK_NOT_VALID_MS не пришло ни \"$G\", ни B5 62 (не тот baud, помехи);
 *   STOPPED    модуль говорил, но молчит дольше PURRGO_GNSS_LINK_STOPPED_MS.
 * \"Нет фикса\" отказом не считается: этого модуль не видит.
 */
#ifndef PURRGO_GNSS_LINK_H
#define PURRGO_GNSS_LINK_H

#include <stdbool.h>
#include <stdint.h>

/* Сколько ждать первых байтов после включения, мс (запуск модуля - доли секунды). */
#ifndef PURRGO_GNSS_LINK_NO_DATA_MS
#define PURRGO_GNSS_LINK_NO_DATA_MS 10000U
#endif

/* Сколько ждать распознаваемого протокола, если байты идут, мс. */
#ifndef PURRGO_GNSS_LINK_NOT_VALID_MS
#define PURRGO_GNSS_LINK_NOT_VALID_MS 30000U
#endif

/* Сколько молчание после разговора считается отказом, мс (при PSMCT вывод в слежении идёт не реже раза в секунды). */
#ifndef PURRGO_GNSS_LINK_STOPPED_MS
#define PURRGO_GNSS_LINK_STOPPED_MS 30000U
#endif

typedef enum
{
  PURRGO_GNSS_LINK_NONE = 0,
  PURRGO_GNSS_LINK_ALIVE,
  PURRGO_GNSS_LINK_NO_DATA,
  PURRGO_GNSS_LINK_NOT_VALID,
  PURRGO_GNSS_LINK_STOPPED
} purrgo_gnss_link_event_t;

typedef struct
{
  uint32_t t_start;      /* включение модуля */
  uint32_t t_bytes;      /* когда последний раз менялось число байт */
  uint32_t bytes_seen;   /* число байт на прошлом вызове */
  bool alive;            /* модуль заговорил */
  bool reported;         /* отказ уже сообщён (до следующего ALIVE или start) */
} purrgo_gnss_link_t;

/* Модуль только что включён. */
void purrgo_gnss_link_start(purrgo_gnss_link_t *l, uint32_t now_ms);

/* Раз за проход главного цикла, пока модуль включён. bytes - принято с включения, heard - см. gnss_session.h. */
purrgo_gnss_link_event_t purrgo_gnss_link_poll(purrgo_gnss_link_t *l, uint32_t now_ms, uint32_t bytes, bool heard);

#endif /* PURRGO_GNSS_LINK_H */
