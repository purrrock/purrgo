/*
 * Шаг 7.2b: минимальная работа с кадрами UBX (u-blox M10, SPG 5.10): сборка кадра, разбор потока байт с проверкой
 * контрольной суммы. Чистая логика без HAL (проверяется на хосте, см. tests/ubx_test.c).
 *
 * Кадр: B5 62, класс, номер, длина (2 байта, LE), данные, CK_A, CK_B (Fletcher-8 по классу, номеру, длине и данным).
 */
#ifndef PURRGO_UBX_H
#define PURRGO_UBX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define UBX_SYNC1 0xB5U
#define UBX_SYNC2 0x62U

#define UBX_CLS_NAV 0x01U
#define UBX_CLS_ACK 0x05U
#define UBX_CLS_CFG 0x06U
#define UBX_CLS_MON 0x0AU

#define UBX_ID_NAV_PVT   0x07U
#define UBX_ID_ACK_NAK   0x00U
#define UBX_ID_ACK_ACK   0x01U
#define UBX_ID_CFG_VALSET 0x8AU
#define UBX_ID_MON_VER   0x04U

/* Слои конфигурации для CFG-VALSET (битовая маска). */
#define UBX_LAYER_RAM   0x01U
#define UBX_LAYER_BBR   0x02U
#define UBX_LAYER_FLASH 0x04U

/* CFG-MSGOUT-UBX_NAV_PVT_UART1 (U1, число сообщений на эпоху). */
#define UBX_KEY_MSGOUT_NAV_PVT_UART1 0x20910007UL

/* Шаг 7.5: CFG-UART1OUTPROT-NMEA (L): 0 - NMEA на UART1 не выдаётся совсем (один ключ вместо шести MSGOUT); CFG-MSGOUT-UBX_NAV_SAT_UART1 (U1). */
#define UBX_KEY_UART1OUTPROT_NMEA    0x10740002UL
#define UBX_KEY_MSGOUT_NAV_SAT_UART1 0x20910016UL

/* Шаг 7.7: набор систем и энергосбережение (CFG-SIGNAL-*, CFG-PM-*), ключи из SPG 5.10 (как в /stm32). */
#define UBX_KEY_SIGNAL_SBAS_ENA     0x10310020UL   /* L: в PSM SBAS не принимается */
#define UBX_KEY_SIGNAL_BDS_B1C_ENA  0x1031000FUL   /* L: BeiDou B1C в PSM не поддерживается */
#define UBX_KEY_PM_DONOTENTEROFF    0x10D00008UL   /* L: при потере фикса не уходить в Inactive */
#define UBX_KEY_PM_OPERATEMODE      0x20D00001UL   /* E1: 0 FULL, 1 PSMOO, 2 PSMCT */
#define UBX_PM_MODE_PSMCT           2U

/* Размер буфера данных разборщика: MON-VER с девятью расширениями ~ 310 байт, NAV-PVT 92. */
#define UBX_PAYLOAD_MAX 400U
/* Кадр без данных - 8 байт. */
#define UBX_FRAME_OVERHEAD 8U

/*
 * Собрать кадр в out (cap - размер out). Возвращает длину кадра или 0, если не помещается или len > 0xFFFF.
 * payload может быть NULL при len = 0.
 */
size_t ubx_build(uint8_t *out, size_t cap, uint8_t cls, uint8_t id, const uint8_t *payload, uint16_t len);

/* CFG-VALSET с одним ключом размером 1 байт (U1/L/E1). Возвращает длину кадра или 0. */
size_t ubx_build_valset_u1(uint8_t *out, size_t cap, uint8_t layers, uint32_t key, uint8_t value);

/* Опрос без данных (например MON-VER: класс 0x0A, номер 0x04). */
size_t ubx_build_poll(uint8_t *out, size_t cap, uint8_t cls, uint8_t id);

/* Шаг 7.2c: нужные поля UBX-NAV-PVT (92 байта данных, SPG 5.10, протокол 34.10). */
#define UBX_NAV_PVT_LEN 92U
#define UBX_PVT_VALID_DATE     0x01U   /* valid, бит 0: дата верна */
#define UBX_PVT_VALID_TIME     0x02U   /* valid, бит 1: время верно */
#define UBX_PVT_VALID_RESOLVED 0x04U   /* valid, бит 2: время полностью определено (без неоднозначности) */
#define UBX_PVT_FLAG_FIXOK     0x01U   /* flags, бит 0: gnssFixOK */

typedef struct
{
  uint16_t year;       /* UTC */
  uint8_t  month;
  uint8_t  day;
  uint8_t  hour;
  uint8_t  min;
  uint8_t  sec;
  uint8_t  valid;      /* UBX_PVT_VALID_* */
  uint8_t  fix_type;   /* 0 нет, 1 счисление, 2 2D, 3 3D, 4 GNSS+счисление, 5 только время */
  uint8_t  flags;      /* UBX_PVT_FLAG_* */
  uint8_t  num_sv;
  uint32_t hacc_mm;    /* оценка горизонтальной точности, мм */
  uint16_t pdop;       /* PDOP * 100 */
} ubx_nav_pvt_t;

/* Разобрать данные NAV-PVT. false, если len != UBX_NAV_PVT_LEN или аргумент NULL. */
bool ubx_parse_nav_pvt(const uint8_t *payload, uint16_t len, ubx_nav_pvt_t *out);

typedef enum
{
  UBX_FEED_NEED_MORE = 0,  /* байт принят, кадр не закончен */
  UBX_FEED_FRAME,          /* кадр принят, контрольная сумма верна (поля cls, id, len, payload) */
  UBX_FEED_BAD,            /* кадр закончился, но сумма неверна: отброшен */
  UBX_FEED_NOT_UBX         /* после B5 не пришёл 62: байт не принадлежит UBX, разбор сброшен (байт отдать дальше) */
} ubx_feed_t;

typedef struct
{
  uint8_t  state;
  uint8_t  cls;
  uint8_t  id;
  uint16_t len;        /* длина данных по заголовку */
  uint16_t idx;        /* принято байт данных */
  uint8_t  ck_a;
  uint8_t  ck_b;
  bool     oversize;   /* len > UBX_PAYLOAD_MAX: данные не сохраняются, сумма проверяется */
  uint8_t  payload[UBX_PAYLOAD_MAX];
} ubx_parser_t;

void ubx_parser_reset(ubx_parser_t *p);

/* Идёт ли разбор кадра (после B5). Байты в это время отдавать только в ubx_parser_feed(). */
bool ubx_parser_busy(const ubx_parser_t *p);

/* Начать разбор: вызывается на байт 0xB5 (sync 1), когда разбор не идёт. */
void ubx_parser_begin(ubx_parser_t *p);

/* Подать следующий байт, пока ubx_parser_busy(). */
ubx_feed_t ubx_parser_feed(ubx_parser_t *p, uint8_t b);

#endif /* PURRGO_UBX_H */
