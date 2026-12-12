/*
 * Когда слать настройку приёмнику GNSS (шаг 9.1.12). Без HAL: время и байты приходят параметрами, host-тест
 * tests/gnss_session_test.c.
 *
 * Настройка уходит, когда модуль заговорил (начало NMEA или кадра UBX) и прошла пауза SETTLE, либо по таймауту
 * SILENT, если он молчит. Пока не пришёл ни один ACK/NAK, отправка повторяется (не больше MAX_TRIES раз).
 */
#ifndef PURRGO_GNSS_SESSION_H
#define PURRGO_GNSS_SESSION_H

#include <stdbool.h>
#include <stdint.h>

#define PURRGO_GNSS_SESSION_SETTLE_MS 300U    /* модуль уже говорит: дать ему догрузиться */
#define PURRGO_GNSS_SESSION_SILENT_MS 1500U   /* модуль молчит: отправить всё равно */
#define PURRGO_GNSS_SESSION_ACK_MS    3500U   /* ожидание ответов на настройку */
#define PURRGO_GNSS_SESSION_MAX_TRIES 3U

typedef enum
{
  PURRGO_GNSS_SESSION_IDLE = 0,
  PURRGO_GNSS_SESSION_WAIT_RX,    /* ждём первые байты модуля */
  PURRGO_GNSS_SESSION_SETTLE,
  PURRGO_GNSS_SESSION_WAIT_ACK,
  PURRGO_GNSS_SESSION_DONE
} purrgo_gnss_session_state_t;

typedef struct
{
  purrgo_gnss_session_state_t state;
  uint32_t t;          /* начало состояния */
  uint8_t tries;       /* сколько раз отправлено */
  uint8_t prev;        /* предыдущий байт потока (поиск "$G" и B5 62) */
} purrgo_gnss_session_t;

/* Модуль только что включён или сменился профиль. */
void purrgo_gnss_session_start(purrgo_gnss_session_t *s, uint32_t now_ms);

/* Каждый принятый байт. */
void purrgo_gnss_session_byte(purrgo_gnss_session_t *s, uint32_t now_ms, uint8_t byte);

/*
 * true - пора отправить настройку (после отправки вызвать purrgo_gnss_session_sent()). replies и count - сколько
 * ответов ACK/NAK пришло и на сколько кадров (purrgo_gnss_ubx_cfg_replies/count).
 */
bool purrgo_gnss_session_poll(purrgo_gnss_session_t *s, uint32_t now_ms, uint8_t replies, uint8_t count);

void purrgo_gnss_session_sent(purrgo_gnss_session_t *s, uint32_t now_ms);

/* Через сколько мс сработает срок (UINT32_MAX - сроков нет). */
uint32_t purrgo_gnss_session_wait_ms(const purrgo_gnss_session_t *s, uint32_t now_ms);

#endif /* PURRGO_GNSS_SESSION_H */
