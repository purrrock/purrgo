#ifndef PURRGO_NMEA_PARSE_H
#define PURRGO_NMEA_PARSE_H

/*
 * Минимальный целочисленный разбор NMEA 0183: только RMC, GGA и GSA - то, что нужно запасному
 * пути ядра, когда UBX-NAV-PVT недоступен (приёмник не принял настройку UBX, PURRGO_GNSS_UBX = 0
 * или PURRGO_GNSS_UBX_NMEA = 1). Без float и double.
 *
 * Происхождение: урезанный и переписанный без varargs/strtol разбор из библиотеки minmea
 * (Kosma Moczek, WTFPL/MIT/LGPL; https://github.com/kosma/minmea), которая раньше подключалась
 * сабмодулем. Формат полей, их допуски и отказы те же, что у minmea_scan().
 *
 * Строка - С-строка "$...*HH" (CR/LF в конце допускаются). Все функции разбора возвращают false
 * при любой ошибке формата и тогда оставляют выходную структуру в неопределённом состоянии.
 */

#include <stdbool.h>
#include <stdint.h>

/* Десятичное число как целое со знаком и десятичным масштабом: "12.34" -> {1234, 100}. */
typedef struct {
    int32_t value;
    int32_t scale;   /* 0 - поле пустое */
} nmea_float_t;

typedef struct {
    int day;     /* -1 - поле пустое */
    int month;
    int year;    /* две последние цифры года */
} nmea_date_t;

typedef struct {
    int hours;   /* -1 - поле пустое */
    int minutes;
    int seconds;
} nmea_time_t;

typedef enum {
    NMEA_SENTENCE_OTHER = 0,   /* неизвестная или не нужная ядру фраза (GSV, GLL, VTG, TXT...) */
    NMEA_SENTENCE_RMC,
    NMEA_SENTENCE_GGA,
    NMEA_SENTENCE_GSA
} nmea_sentence_t;

typedef struct {
    bool valid;              /* статус 'A' */
    nmea_time_t time;
    nmea_float_t latitude;   /* DDMM.MMMMM, знак учтён */
    nmea_float_t longitude;  /* DDDMM.MMMMM, знак учтён */
    nmea_float_t speed;      /* узлы */
    nmea_float_t course;     /* градусы */
    nmea_date_t date;
} nmea_rmc_t;

typedef struct {
    int fix_quality;
    int satellites_tracked;
    nmea_float_t hdop;
    nmea_float_t altitude;   /* метры над средним уровнем моря */
} nmea_gga_t;

typedef struct {
    int fix_type;            /* 1 - нет фикса, 2 - 2D, 3 - 3D */
    nmea_float_t pdop;
    nmea_float_t hdop;
    nmea_float_t vdop;
} nmea_gsa_t;

/* Строгая проверка: начинается с '$', контрольная сумма обязательна и верна, после неё только CR/LF. */
bool nmea_check(const char *sentence);

/* Две буквы источника ("GP", "GN", "GL"...) в talker[0..1], talker[2] = '\0'. */
bool nmea_talker_id(char talker[3], const char *sentence);

/* Тип фразы по трём буквам после идентификатора источника. Контрольную сумму не проверяет. */
nmea_sentence_t nmea_sentence_id(const char *sentence);

bool nmea_parse_rmc(nmea_rmc_t *out, const char *sentence);
bool nmea_parse_gga(nmea_gga_t *out, const char *sentence);
bool nmea_parse_gsa(nmea_gsa_t *out, const char *sentence);

#endif /* PURRGO_NMEA_PARSE_H */
