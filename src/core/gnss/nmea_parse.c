#include "nmea_parse.h"

#include <string.h>

/* Символ внутри поля: печатный ASCII, кроме разделителей. */
static bool is_field_char(char c)
{
    return (c >= 0x20) && (c < 0x7F) && (c != ',') && (c != '*');
}

static bool is_digit(char c)
{
    return (c >= '0') && (c <= '9');
}

static int hex_value(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

bool nmea_check(const char *s)
{
    if (*s++ != '$') {
        return false;
    }

    uint8_t sum = 0U;
    /* В сумму входят все печатные символы до '*', в том числе запятые. */
    while (*s != '*' && *s >= 0x20 && *s < 0x7F) {
        sum ^= (uint8_t)*s++;
    }
    if (*s != '*') {
        return false;           /* строго: без контрольной суммы фраза отбрасывается */
    }
    s++;

    const int hi = hex_value(s[0]);
    if (hi < 0) {
        return false;
    }
    const int lo = hex_value(s[1]);
    if (lo < 0) {
        return false;
    }
    if ((int)sum != ((hi << 4) | lo)) {
        return false;
    }
    s += 2;

    while (*s == '\r' || *s == '\n') {
        s++;
    }
    return *s == '\0';
}

/* ---- Поля -------------------------------------------------------------------------------------
 *
 * Разбор идёт слева направо по полям, разделённым запятыми. cur - начало текущего поля или NULL,
 * если поля кончились. Любая ошибка сбрасывает ok, и последующие вызовы ничего не делают.
 */
typedef struct {
    const char *cur;
    bool ok;
} walker_t;

static void w_init(walker_t *w, const char *sentence)
{
    w->cur = sentence;
    w->ok = true;
}

static void w_advance(walker_t *w)
{
    const char *p = w->cur;
    while (is_field_char(*p)) {
        p++;
    }
    w->cur = (*p == ',') ? (p + 1) : NULL;
}

/* Поле обязано существовать (пустое - допустимо). */
static bool w_have(walker_t *w)
{
    if (w->ok && w->cur == NULL) {
        w->ok = false;
    }
    return w->ok;
}

static void w_skip(walker_t *w)
{
    if (w_have(w)) {
        w_advance(w);
    }
}

static void w_char(walker_t *w, char *out)
{
    if (!w_have(w)) {
        return;
    }
    *out = is_field_char(*w->cur) ? *w->cur : '\0';
    w_advance(w);
}

/* 'N'/'E' -> 1, 'S'/'W' -> -1, пустое -> 0. */
static void w_direction(walker_t *w, int *out)
{
    if (!w_have(w)) {
        return;
    }
    int v = 0;
    if (is_field_char(*w->cur)) {
        switch (*w->cur) {
            case 'N':
            case 'E':
                v = 1;
                break;
            case 'S':
            case 'W':
                v = -1;
                break;
            default:
                w->ok = false;
                return;
        }
    }
    *out = v;
    w_advance(w);
}

static void w_float(walker_t *w, nmea_float_t *out)
{
    if (!w_have(w)) {
        return;
    }

    int sign = 0;
    int32_t value = -1;
    int32_t scale = 0;

    for (const char *f = w->cur; is_field_char(*f); f++) {
        if (*f == '+' && sign == 0 && value == -1) {
            sign = 1;
        } else if (*f == '-' && sign == 0 && value == -1) {
            sign = -1;
        } else if (is_digit(*f)) {
            const int32_t digit = (int32_t)(*f - '0');
            if (value == -1) {
                value = 0;
            }
            if (value > (INT32_MAX - digit) / 10) {
                if (scale != 0) {
                    break;                  /* лишние знаки после точки отбрасываются */
                }
                w->ok = false;              /* целая часть не помещается */
                return;
            }
            value = (10 * value) + digit;
            if (scale != 0) {
                scale *= 10;
            }
        } else if (*f == '.' && scale == 0) {
            scale = 1;
        } else if (*f == ' ') {
            /* Пробелы в начале поля - не по стандарту, но некоторые модули так делают. */
            if (sign != 0 || value != -1 || scale != 0) {
                w->ok = false;
                return;
            }
        } else {
            w->ok = false;
            return;
        }
    }

    if ((sign != 0 || scale != 0) && value == -1) {
        w->ok = false;                      /* знак или точка без цифр */
        return;
    }
    if (value == -1) {
        value = 0;                          /* поле пустое */
        scale = 0;
    } else if (scale == 0) {
        scale = 1;                          /* без десятичной точки */
    }
    if (sign != 0) {
        value *= sign;
    }

    out->value = value;
    out->scale = scale;
    w_advance(w);
}

/* Целое со знаком; пустое поле - 0; мусор и переполнение - ошибка. */
static void w_int(walker_t *w, int *out)
{
    if (!w_have(w)) {
        return;
    }

    const char *f = w->cur;
    while (*f == ' ') {
        f++;
    }
    bool negative = false;
    if (*f == '+' || *f == '-') {
        negative = (*f == '-');
        f++;
    }

    int32_t value = 0;
    bool any = false;
    while (is_digit(*f)) {
        const int32_t digit = (int32_t)(*f - '0');
        if (value > (INT32_MAX - digit) / 10) {
            w->ok = false;
            return;
        }
        value = (10 * value) + digit;
        any = true;
        f++;
    }

    if (!any) {
        if (is_field_char(*w->cur)) {       /* не пусто и без цифр */
            w->ok = false;
            return;
        }
        value = 0;
    } else if (is_field_char(*f)) {         /* за числом ещё что-то: "12x" */
        w->ok = false;
        return;
    }

    *out = (int)(negative ? -value : value);
    w_advance(w);
}

/* Ровно шесть цифр подряд: ччммсс или ддммгг. false - ошибка формата. */
static bool six_digits(const char *f, int *a, int *b, int *c)
{
    for (int i = 0; i < 6; i++) {
        if (!is_digit(f[i])) {
            return false;
        }
    }
    *a = ((f[0] - '0') * 10) + (f[1] - '0');
    *b = ((f[2] - '0') * 10) + (f[3] - '0');
    *c = ((f[4] - '0') * 10) + (f[5] - '0');
    return true;
}

static void w_time(walker_t *w, nmea_time_t *out)
{
    if (!w_have(w)) {
        return;
    }
    int h = -1, m = -1, s = -1;
    if (is_field_char(*w->cur) && !six_digits(w->cur, &h, &m, &s)) {
        w->ok = false;
        return;
    }
    out->hours = h;                         /* доли секунды (".00") ядру не нужны */
    out->minutes = m;
    out->seconds = s;
    w_advance(w);
}

static void w_date(walker_t *w, nmea_date_t *out)
{
    if (!w_have(w)) {
        return;
    }
    int d = -1, m = -1, y = -1;
    if (is_field_char(*w->cur) && !six_digits(w->cur, &d, &m, &y)) {
        w->ok = false;
        return;
    }
    out->day = d;
    out->month = m;
    out->year = y;
    w_advance(w);
}

/* Первое поле: "$" + 5 символов (источник из двух букв и тип из трёх). */
static bool w_header(walker_t *w, char talker[2], char type[3])
{
    if (!w_have(w)) {
        return false;
    }
    const char *f = w->cur;
    if (f[0] != '$') {
        w->ok = false;
        return false;
    }
    for (int i = 0; i < 5; i++) {
        if (!is_field_char(f[1 + i])) {
            w->ok = false;
            return false;
        }
    }
    talker[0] = f[1];
    talker[1] = f[2];
    type[0] = f[3];
    type[1] = f[4];
    type[2] = f[5];
    w_advance(w);
    return true;
}

bool nmea_talker_id(char talker[3], const char *sentence)
{
    walker_t w;
    char t[2];
    char type[3];

    w_init(&w, sentence);
    if (!w_header(&w, t, type)) {
        return false;
    }
    talker[0] = t[0];
    talker[1] = t[1];
    talker[2] = '\0';
    return true;
}

nmea_sentence_t nmea_sentence_id(const char *sentence)
{
    walker_t w;
    char talker[2];
    char type[3];

    w_init(&w, sentence);
    if (!w_header(&w, talker, type)) {
        return NMEA_SENTENCE_OTHER;
    }
    if (memcmp(type, "RMC", 3) == 0) return NMEA_SENTENCE_RMC;
    if (memcmp(type, "GGA", 3) == 0) return NMEA_SENTENCE_GGA;
    if (memcmp(type, "GSA", 3) == 0) return NMEA_SENTENCE_GSA;
    return NMEA_SENTENCE_OTHER;
}

/*
 * $GPRMC,081836,A,3751.65,S,14507.36,E,000.0,360.0,130998,011.3,E*62
 * Поля магнитного склонения обязательны по форме (как в minmea), значения не используются.
 */
bool nmea_parse_rmc(nmea_rmc_t *out, const char *sentence)
{
    walker_t w;
    char talker[2];
    char type[3];
    char validity = '\0';
    int lat_dir = 0;
    int lon_dir = 0;
    int var_dir = 0;
    nmea_float_t variation = {0, 0};

    w_init(&w, sentence);
    if (!w_header(&w, talker, type) || memcmp(type, "RMC", 3) != 0) {
        return false;
    }
    w_time(&w, &out->time);
    w_char(&w, &validity);
    w_float(&w, &out->latitude);
    w_direction(&w, &lat_dir);
    w_float(&w, &out->longitude);
    w_direction(&w, &lon_dir);
    w_float(&w, &out->speed);
    w_float(&w, &out->course);
    w_date(&w, &out->date);
    w_float(&w, &variation);
    w_direction(&w, &var_dir);
    if (!w.ok) {
        return false;
    }

    out->valid = (validity == 'A');
    out->latitude.value *= lat_dir;
    out->longitude.value *= lon_dir;
    return true;
}

/* $GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47 */
bool nmea_parse_gga(nmea_gga_t *out, const char *sentence)
{
    walker_t w;
    char talker[2];
    char type[3];
    nmea_time_t time = {0, 0, 0};
    nmea_float_t lat = {0, 0};
    nmea_float_t lon = {0, 0};
    nmea_float_t height = {0, 0};
    nmea_float_t dgps_age = {0, 0};
    char units = '\0';
    int lat_dir = 0;
    int lon_dir = 0;

    w_init(&w, sentence);
    if (!w_header(&w, talker, type) || memcmp(type, "GGA", 3) != 0) {
        return false;
    }
    w_time(&w, &time);
    w_float(&w, &lat);
    w_direction(&w, &lat_dir);
    w_float(&w, &lon);
    w_direction(&w, &lon_dir);
    w_int(&w, &out->fix_quality);
    w_int(&w, &out->satellites_tracked);
    w_float(&w, &out->hdop);
    w_float(&w, &out->altitude);
    w_char(&w, &units);                     /* единицы высоты ('M') */
    w_float(&w, &height);                   /* геоид */
    w_char(&w, &units);
    w_float(&w, &dgps_age);
    w_skip(&w);                             /* номер станции DGPS: поле должно существовать */
    return w.ok;
}

/* $GPGSA,A,3,04,05,,09,12,,,24,,,,,2.5,1.3,2.1*39 */
bool nmea_parse_gsa(nmea_gsa_t *out, const char *sentence)
{
    walker_t w;
    char talker[2];
    char type[3];
    char mode = '\0';
    int sat = 0;

    w_init(&w, sentence);
    if (!w_header(&w, talker, type) || memcmp(type, "GSA", 3) != 0) {
        return false;
    }
    w_char(&w, &mode);
    w_int(&w, &out->fix_type);
    for (int i = 0; i < 12; i++) {
        w_int(&w, &sat);                    /* номера спутников решения ядру не нужны */
    }
    w_float(&w, &out->pdop);
    w_float(&w, &out->hdop);
    w_float(&w, &out->vdop);
    return w.ok;
}
