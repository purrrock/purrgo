#include "purrgo/config.h"
#include "purrgo/fs_hal.h"
#include "purrgo/logger.h"
#include "purrgo/purrgo_format.h"
#include "purrgo/purrgo_time.h"
#include "purrgo/supply.h"
#include "purrgo/utc_hint.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>


/*
 * Размер буферов чтения и записи PURRGO.CFG (на стеке, одновременно живёт один).
 * Один размер для обоих: файл, который записало устройство, читается целиком;
 * запас остаётся под комментарии и пустые строки при ручной правке (строки за
 * пределами буфера не читаются).
 *
 * Наихудший размер записи (проверяется _Static_assert ниже): поля фиксированной
 * длины и ключи, MAP_DIR (до PURRGO_FS_MAX_PATH + 31 символов), ROUTE_FILE,
 * BOOK_FILE, WPT_NAME и по строке на каждый слой карты.
 */
#define CONFIG_MAX_SIZE      1536
#define CONFIG_SAVE_MAX_SIZE CONFIG_MAX_SIZE

/* Ключи и числа фиксированной длины без MAP_DIR/ROUTE_FILE/BOOK_FILE/WPT_NAME и слоёв. */
#define CONFIG_SAVE_FIXED_MAX 320U
/* "LAYER_<ключ>=0\n": самый длинный ключ LANDUSE_LABELS / WATER_LABELS. */
#define CONFIG_SAVE_LAYER_MAX 24U

_Static_assert(
    CONFIG_SAVE_FIXED_MAX
        + (sizeof(((purrgo_config_t*)0)->map_dir) - 1U)
        + (sizeof(((purrgo_config_t*)0)->route_file) - 1U)
        + (sizeof(((purrgo_config_t*)0)->book_file) - 1U)
        + (sizeof(((purrgo_config_t*)0)->wpt_name) - 1U)
        + (PURRGO_LAYER_COUNT * CONFIG_SAVE_LAYER_MAX)
        + 1U <= CONFIG_SAVE_MAX_SIZE,
    "PURRGO.CFG: буфер сохранения меньше наихудшего размера записи"
);


purrgo_config_t app_config;

/* Хук перед сохранением (см. purrgo_config_set_presave_hook()). */
static purrgo_config_presave_fn s_presave_hook;

void purrgo_config_set_presave_hook(purrgo_config_presave_fn fn)
{
    s_presave_hook = fn;
}


/*
 * Слои карты: единственная таблица для файла PURRGO.CFG, меню MAP LAYERS и
 * значений по умолчанию. Индекс в таблице = purrgo_layer_t.
 */
static const struct {
    const char* key;      /* LAYER_<key>=0|1 в PURRGO.CFG */
    const char* title;    /* пункт меню */
    bool        on;       /* по умолчанию */
} s_layers[PURRGO_LAYER_COUNT] = {
    [PURRGO_LAYER_LANDUSE]        = { "LANDUSE",        "Landuse",        true  },
    [PURRGO_LAYER_WATER]          = { "WATER",          "Water",          true  },
    [PURRGO_LAYER_LANDUSE_LABELS] = { "LANDUSE_LABELS", "Landuse labels", true  },
    [PURRGO_LAYER_WATER_LABELS]   = { "WATER_LABELS",   "Water labels",   true  },
    [PURRGO_LAYER_ROADS]          = { "ROADS",          "Roads",          true  },
    [PURRGO_LAYER_POI]            = { "POI",            "POI",            true  },
    [PURRGO_LAYER_POI_LABELS]     = { "POI_LABELS",     "POI labels",     true  },
    [PURRGO_LAYER_ROUTE]          = { "ROUTE",          "Route",          false },
    [PURRGO_LAYER_WAYPOINT]       = { "WAYPOINT",       "Waypoints",      false },
    [PURRGO_LAYER_TRACK]          = { "TRACK",          "Track",          true  },
};

const char* purrgo_layer_title(purrgo_layer_t id)
{
    return ((unsigned)id < PURRGO_LAYER_COUNT) ? s_layers[id].title : "";
}

uint16_t purrgo_layers_default(void)
{
    uint16_t mask = 0;
    for (unsigned i = 0; i < PURRGO_LAYER_COUNT; i++) {
        if (s_layers[i].on) {
            mask = (uint16_t)(mask | (1u << i));
        }
    }
    return mask;
}

/* Слой по ключу из PURRGO.CFG (без префикса LAYER_); -1 - неизвестный ключ. */
static int layer_find(const char* key)
{
    for (int i = 0; i < PURRGO_LAYER_COUNT; i++) {
        if (strcmp(key, s_layers[i].key) == 0) {
            return i;
        }
    }
    return -1;
}


/*
 * Внутренний парсер целочисленных значений.
 *
 * Реализован вместо atoi(), чтобы контролировать тип результата
 * и обработку переполнения.
 */
static int32_t parse_int32(const char* str)
{
    int64_t res = 0;
    int32_t sign = 1;

    /*
     * Пропуск пробелов.
     */
    while (*str == ' ' || *str == '\t') {
        str++;
    }

    /*
     * Определение знака.
     */
    if (*str == '-') {
        sign = -1;
        str++;
    }
    else if (*str == '+') {
        str++;
    }

    /*
     * Чтение числовой части с накоплением в int64_t.
     */
    while (*str >= '0' && *str <= '9') {
        int32_t digit = *str - '0';

        if (res > INT32_MAX / 10 || (res == INT32_MAX / 10 && digit > (sign == 1 ? 7 : 8))) {
            return sign == 1 ? INT32_MAX : INT32_MIN;
        }

        res = res * 10 + digit;
        str++;
    }

    if (sign == -1) {
        res = -res;
    }

    return (int32_t)res;
}


/* Шестнадцатеричное 32-битное значение (CRC); 0 при пустой строке или ошибке. */
static bool parse_hex32(const char* str, uint32_t* out)
{
    uint64_t res = 0;
    int digits = 0;

    while (*str == ' ' || *str == '\t') {
        str++;
    }
    for (; digits < 8; digits++, str++) {
        char c = *str;
        uint32_t d;
        if (c >= '0' && c <= '9') {
            d = (uint32_t)(c - '0');
        } else if (c >= 'A' && c <= 'F') {
            d = (uint32_t)(c - 'A') + 10u;
        } else if (c >= 'a' && c <= 'f') {
            d = (uint32_t)(c - 'a') + 10u;
        } else {
            break;
        }
        res = (res << 4) | d;
    }
    if (digits == 0 || (*str != '\0' && *str != ' ' && *str != '\t')) {
        return false;
    }
    *out = (uint32_t)res;
    return true;
}



/*
 * LAST_UTC: последнее известное время UTC в виде YYYY-MM-DDTHH:MM:SSZ (удобно править руками). В RAM -
 * секунды от 01.01.2000 (app_config.last_utc_epoch). Пустое значение или другой формат - время неизвестно.
 */
#define UTC_TEXT_LEN 20U   /* "2026-11-25T10:20:30Z" */

static bool utc_digits(const char *p, unsigned n, uint32_t *out)
{
    uint32_t v = 0U;

    for (unsigned i = 0U; i < n; i++) {
        if (p[i] < '0' || p[i] > '9') {
            return false;
        }
        v = v * 10U + (uint32_t)(p[i] - '0');
    }
    *out = v;
    return true;
}

static bool parse_utc_text(const char *val, uint32_t *epoch)
{
    uint32_t y, mo, d, h, mi, s;

    if (strlen(val) != UTC_TEXT_LEN ||
        val[4] != '-' || val[7] != '-' || val[10] != 'T' || val[13] != ':' || val[16] != ':' || val[19] != 'Z') {
        return false;
    }
    if (!utc_digits(val, 4U, &y) || !utc_digits(val + 5, 2U, &mo) || !utc_digits(val + 8, 2U, &d) ||
        !utc_digits(val + 11, 2U, &h) || !utc_digits(val + 14, 2U, &mi) || !utc_digits(val + 17, 2U, &s)) {
        return false;
    }
    if (y < 2000U || y > 2099U) {
        return false;
    }
    return purrgo_time_datetime_to_epoch((uint8_t)(y - 2000U), (uint8_t)mo, (uint8_t)d,
                                         (uint8_t)h, (uint8_t)mi, (uint8_t)s, epoch);
}

/* Пустая строка, если время неизвестно (0) или вне 2000-2099. */
static void format_utc_text(uint32_t epoch, char *buf, size_t size)
{
    uint8_t y, mo, d, h, mi, s;

    buf[0] = '\0';
    if (epoch == 0U || !purrgo_time_epoch_to_datetime(epoch, &y, &mo, &d, &h, &mi, &s)) {
        return;
    }
    (void)purrgo_snprintf(buf, size, "%04u-%02u-%02uT%02u:%02u:%02uZ", 2000U + (unsigned)y,
                          (unsigned)mo, (unsigned)d, (unsigned)h, (unsigned)mi, (unsigned)s);
}

/*
 * Проверка MAP_DIR из PURRGO.CFG. Каталог карты - полный путь (например
 * "0:/PURRGO/MAPS/name"), поэтому '/' и ':' допустимы, в отличие от имён
 * ROUTE_FILE и BOOK_FILE. Отбрасываются обратная косая черта, управляющие
 * символы и компоненты "..". Сам путь к каталогу карт платформы ("../../.."
 * в PC-эмуляторе) проверке не подлежит, проверяется только остаток после него.
 */
static bool map_dir_is_valid(const char* path)
{
    if (path[0] == '\0') {
        return false;
    }

    const char* maps = purrgo_fs_get_maps_path();
    const size_t maps_len = strlen(maps);
    if (maps_len > 0 && strncmp(path, maps, maps_len) == 0 &&
        (path[maps_len] == '\0' || path[maps_len] == '/')) {
        path += maps_len;
    }

    for (const char* p = path; *p != '\0'; p++) {
        if (*p == '\\' || (unsigned char)*p < 0x20u) {
            return false;
        }
    }

    for (const char* p = path; *p != '\0'; ) {
        const char* end = strchr(p, '/');
        const size_t len = (end != NULL) ? (size_t)(end - p) : strlen(p);

        if (len == 2 && p[0] == '.' && p[1] == '.') {
            return false;
        }
        if (end == NULL) {
            break;
        }
        p = end + 1;
    }
    return true;
}

/*
 * Проверка имени файла (ROUTE_FILE, BOOK_FILE): только имя без пути, не скрытое.
 */
static bool name_is_plain(const char* val)
{
    return strchr(val, '/') == NULL && strchr(val, '\\') == NULL && val[0] != '.';
}


/*
 * Таблица параметров PURRGO.CFG: единственное место, где описан параметр.
 * По ней работают значения по умолчанию (purrgo_config_init), разбор файла
 * (purrgo_config_load) и запись (purrgo_config_save). Порядок строк = порядок
 * ключей в файле. Новый параметр: поле в purrgo_config_t и одна строка здесь.
 *
 *   CFG_INT    знаковое целое 1/2/4 байта, значение в [min, max]
 *   CFG_UINT   беззнаковое целое или enum (размер берётся из sizeof поля)
 *   CFG_BOOL   0|1 (другие значения игнорируются)
 *   CFG_HEX32  uint32_t, 1-8 шестнадцатеричных цифр
 *   CFG_STR    строка char[]; длина строго меньше размера поля,
 *              valid (если задан) - дополнительная проверка
 *   CFG_UTC    секунды от 2000-01-01, в файле YYYY-MM-DDTHH:MM:SSZ
 *
 * Не в таблице: backlight_on (не хранится), layers (ключи LAYER_*, таблица
 * s_layers выше) и MAP_DIR по умолчанию (путь платформы, задаётся в init).
 */
typedef enum {
    CFG_INT,
    CFG_UINT,
    CFG_BOOL,
    CFG_HEX32,
    CFG_STR,
    CFG_UTC
} cfg_kind_t;

typedef struct {
    const char* key;
    cfg_kind_t  kind;
    size_t      offset;                /* offsetof(purrgo_config_t, поле) */
    size_t      size;                  /* sizeof поля */
    int32_t     min;                   /* CFG_INT, CFG_UINT, CFG_BOOL */
    int32_t     max;
    int32_t     def;                   /* значение по умолчанию (числа) */
    bool      (*valid)(const char*);   /* CFG_STR: доп. проверка, NULL - нет */
} cfg_item_t;

#define CFG_FIELD(f) offsetof(purrgo_config_t, f), sizeof(((purrgo_config_t*)0)->f)

static const cfg_item_t s_cfg[] = {
    { "TZ_MIN",       CFG_INT,   CFG_FIELD(tz_offset_minutes), -720, 840, 180, NULL },
    { "MAP_DIR",      CFG_STR,   CFG_FIELD(map_dir),           0, 0, 0, map_dir_is_valid },
    { "ROUTE_FILE",   CFG_STR,   CFG_FIELD(route_file),        0, 0, 0, name_is_plain },
    { "ROUTE_SRC",    CFG_BOOL,  CFG_FIELD(route_from_tracks), 0, 1, 0, NULL },
    { "LAST_LAT_1E7", CFG_INT,   CFG_FIELD(last_lat_1e7),      -900000000, 900000000, 537135000, NULL },
    { "LAST_LON_1E7", CFG_INT,   CFG_FIELD(last_lon_1e7),      -1800000000, 1800000000, 284199000, NULL },
    { "LAST_UTC",     CFG_UTC,   CFG_FIELD(last_utc_epoch),    0, 0, 0, NULL },
    { "POI_MODE",     CFG_UINT,  CFG_FIELD(poi_mode),          PURRGO_POI_MODE_NO, PURRGO_POI_MODE_ICONS, PURRGO_POI_MODE_ICONS, NULL },
    { "LOG_MODE",     CFG_UINT,  CFG_FIELD(log_mode),          LOGGER_MODE_STANDARD, LOGGER_MODE_OFF, LOGGER_MODE_STANDARD, NULL },
    { "MAP_DETAILS",  CFG_UINT,  CFG_FIELD(map_details),       PURRGO_MAP_DETAILS_LOW, PURRGO_MAP_DETAILS_HIGH, PURRGO_MAP_DETAILS_HIGH, NULL },
    { "POWER_SRC",    CFG_UINT,  CFG_FIELD(power_source),      0, PURRGO_POWER_SRC_COUNT - 1, PURRGO_POWER_SRC_DEFAULT, NULL },
    { "SD_LOG",       CFG_BOOL,  CFG_FIELD(sd_log),            0, 1, 0, NULL },
    /* 0 - OFF, 1 - LOW, 2 - HIGH. Старый файл с SOUND=1 (было ON) читается как LOW. */
    { "SOUND",        CFG_UINT,  CFG_FIELD(sound_level),       PURRGO_SOUND_LEVEL_OFF, PURRGO_SOUND_LEVEL_COUNT - 1, PURRGO_SOUND_LEVEL_OFF, NULL },
    { "BOOK_FILE",    CFG_STR,   CFG_FIELD(book_file),         0, 0, 0, name_is_plain },
    { "BOOK_CRC",     CFG_HEX32, CFG_FIELD(book_crc32),        0, 0, 0, NULL },
    { "BOOK_PAGE",    CFG_UINT,  CFG_FIELD(book_page),         0, INT32_MAX, 0, NULL },
    /* Цель навигации действует, если есть WPT_SET=1 и корректные WPT_LAT и WPT_LON (см. load). */
    { "WPT_SET",      CFG_BOOL,  CFG_FIELD(wpt_valid),         0, 1, 0, NULL },
    { "WPT_LAT",      CFG_INT,   CFG_FIELD(wpt_lat_1e7),       -900000000, 900000000, 0, NULL },
    { "WPT_LON",      CFG_INT,   CFG_FIELD(wpt_lon_1e7),       -1800000000, 1800000000, 0, NULL },
    { "WPT_NAME",     CFG_STR,   CFG_FIELD(wpt_name),          0, 0, 0, NULL },
};

#define CFG_COUNT (sizeof(s_cfg) / sizeof(s_cfg[0]))

_Static_assert(CFG_COUNT <= 32U, "cfg: битовая маска прочитанных ключей - uint32_t");

/* Индекс параметра по ключу; CFG_COUNT - не найден. */
static size_t cfg_find(const char* key)
{
    for (size_t i = 0; i < CFG_COUNT; i++) {
        if (strcmp(key, s_cfg[i].key) == 0) {
            return i;
        }
    }
    return CFG_COUNT;
}

static void cfg_store_int(void* dst, size_t size, int64_t v)
{
    switch (size) {
    case 1: { const uint8_t x = (uint8_t)v;  memcpy(dst, &x, sizeof x); break; }
    case 2: { const uint16_t x = (uint16_t)v; memcpy(dst, &x, sizeof x); break; }
    default: { const uint32_t x = (uint32_t)v; memcpy(dst, &x, sizeof x); break; }
    }
}

static int64_t cfg_fetch_int(const void* src, size_t size, bool is_signed)
{
    switch (size) {
    case 1: { uint8_t x;  memcpy(&x, src, sizeof x); return is_signed ? (int8_t)x  : (int64_t)x; }
    case 2: { uint16_t x; memcpy(&x, src, sizeof x); return is_signed ? (int16_t)x : (int64_t)x; }
    default: { uint32_t x; memcpy(&x, src, sizeof x); return is_signed ? (int32_t)x : (int64_t)x; }
    }
}

/* Применяет значение из файла к полю; false - значение неверное, поле не тронуто. */
static bool cfg_apply(const cfg_item_t* it, const char* val)
{
    void* dst = (uint8_t*)&app_config + it->offset;

    switch (it->kind) {
    case CFG_INT:
    case CFG_UINT:
    case CFG_BOOL: {
        const int32_t v = parse_int32(val);
        if (v < it->min || v > it->max) {
            return false;
        }
        cfg_store_int(dst, it->size, (it->kind == CFG_BOOL) ? (v == 1) : v);
        return true;
    }
    case CFG_HEX32: {
        uint32_t v;
        if (!parse_hex32(val, &v)) {
            return false;
        }
        cfg_store_int(dst, it->size, v);
        return true;
    }
    case CFG_STR: {
        const size_t len = strlen(val);
        if (len >= it->size || (it->valid != NULL && !it->valid(val))) {
            return false;
        }
        memcpy(dst, val, len + 1U);
        return true;
    }
    case CFG_UTC: {
        uint32_t epoch;
        if (!parse_utc_text(val, &epoch)) {
            return false;
        }
        cfg_store_int(dst, it->size, epoch);
        return true;
    }
    }
    return false;
}

/* Дописывает строку "KEY=значение\n"; новая длина или -1 при ошибке/переполнении. */
static int cfg_append(char* buf, size_t size, int len, const cfg_item_t* it)
{
    if (len < 0 || (size_t)len >= size) {
        return -1;
    }

    char*        out = buf + len;
    const size_t room = size - (size_t)len;
    const void*  src = (const uint8_t*)&app_config + it->offset;
    int          n;

    switch (it->kind) {
    case CFG_INT:
    case CFG_BOOL:
        n = purrgo_snprintf(out, room, "%s=%d\n", it->key, (int)cfg_fetch_int(src, it->size, it->kind == CFG_INT));
        break;
    case CFG_UINT:
        n = purrgo_snprintf(out, room, "%s=%u\n", it->key, (unsigned)cfg_fetch_int(src, it->size, false));
        break;
    case CFG_HEX32:
        n = purrgo_snprintf(out, room, "%s=%08X\n", it->key, (unsigned)cfg_fetch_int(src, it->size, false));
        break;
    case CFG_STR:
        n = purrgo_snprintf(out, room, "%s=%.*s\n", it->key, (int)(it->size - 1U), (const char*)src);
        break;
    case CFG_UTC: {
        char text[UTC_TEXT_LEN + 1U];
        format_utc_text((uint32_t)cfg_fetch_int(src, it->size, false), text, sizeof text);
        n = purrgo_snprintf(out, room, "%s=%s\n", it->key, text);
        break;
    }
    default:
        n = -1;
        break;
    }
    return (n < 0) ? -1 : len + n;
}

/* Устаревший ключ POI_ENABLED (0 - NO, 1 - CIRCLES); POI_MODE в файле перекрывает по порядку строк. */
static void cfg_apply_legacy(const char* key, const char* val)
{
    if (strcmp(key, "POI_ENABLED") == 0) {
        const int32_t enabled = parse_int32(val);

        if (enabled == 0) {
            app_config.poi_mode = PURRGO_POI_MODE_NO;
        }
        else if (enabled == 1) {
            app_config.poi_mode = PURRGO_POI_MODE_CIRCLES;
        }
    }
}

void purrgo_config_init(void)
{
    /* Полный сброс: поля, которых нет в таблице, тоже обнуляются. */
    memset(&app_config, 0, sizeof app_config);

    /* Хук привязан к состоянию контроллера карты, а оно сбрасывается вместе с настройками. */
    s_presave_hook = NULL;

    /* Последнее известное время хранится в конфигурации: сброс настроек сбрасывает и его. */
    purrgo_utc_hint_set_floor(0U);

    /* Значения по умолчанию из таблицы параметров (строки и время - пустые/0 после memset). */
    for (size_t i = 0; i < CFG_COUNT; i++) {
        const cfg_item_t* it = &s_cfg[i];

        if (it->kind == CFG_INT || it->kind == CFG_UINT || it->kind == CFG_BOOL) {
            cfg_store_int((uint8_t*)&app_config + it->offset, it->size, it->def);
        }
    }

    app_config.backlight_on = true;

    /* Видимость слоёв карты. */
    app_config.layers = purrgo_layers_default();

    /* Базовый путь к картам для PC-эмулятора. */
    purrgo_snprintf(
        app_config.map_dir,
        sizeof(app_config.map_dir),
        "%s",
        purrgo_fs_get_maps_path()
    );
}

#define CONFIG_PATH_MAX 96

/* Путь временного файла для атомарного сохранения: <config>.TMP */
static bool config_make_tmp_path(char* out, size_t out_size)
{
    int n = purrgo_snprintf(out, out_size, "%s.TMP", purrgo_fs_get_config_path());
    return n > 0 && (size_t)n < out_size;
}

/*
 * Восстановление после прерванного сохранения.
 *
 * purrgo_fs_replace() на FatFs выполняется как "удалить старый, переименовать
 * временный", поэтому при потере питания между этими шагами PURRGO.CFG
 * отсутствует, а полный и синхронизированный PURRGO.CFG.TMP есть.
 * Если рабочего конфига нет, а временный файл заканчивается переводом
 * строки (то есть не оборван посреди записи), завершаем замену.
 */
static void config_recover_interrupted_save(void)
{
    const char* cfg_path = purrgo_fs_get_config_path();

    purrgo_file_t* file = purrgo_fs_open(cfg_path, FS_READ);
    if (file) {
        (void)purrgo_fs_close(file);
        return;
    }

    char tmp_path[CONFIG_PATH_MAX];
    if (!config_make_tmp_path(tmp_path, sizeof(tmp_path))) {
        return;
    }

    file = purrgo_fs_open(tmp_path, FS_READ);
    if (!file) {
        return;
    }

    char buf[CONFIG_MAX_SIZE];
    uint32_t n = purrgo_fs_read(file, (uint8_t*)buf, (uint32_t)sizeof(buf));
    (void)purrgo_fs_close(file);

    if (n > 0 && n < sizeof(buf) && buf[n - 1] == '\n') {
        PURRGO_LOGW("Recovering config from interrupted save\r\n");
        (void)purrgo_fs_replace(tmp_path, cfg_path);
    }
}

bool purrgo_config_load(void)
{
    /*
     * Сначала всегда загружаем значения по умолчанию.
     *
     * Поэтому отсутствие нового ключа в старом PURRGO.CFG
     * не приводит к использованию неинициализированного значения.
     */
    PURRGO_LOG("DEFAULT CONFIG VALUES SET\r\n");
    purrgo_config_init();

    config_recover_interrupted_save();

    PURRGO_LOG("LOADING CONFIG FROM FILE: %s\r\n", purrgo_fs_get_config_path());
    purrgo_file_t* file = purrgo_fs_open(
        purrgo_fs_get_config_path(),
        FS_READ
    );

    if (!file) {
        /*
         * Если файла нет, создаём его с дефолтными значениями.
         */
        purrgo_logger_set_mode(app_config.log_mode);
        PURRGO_LOGW("CONFIG FILE NOT FOUND, SAVING DEFAULTS TO FILE: %s\r\n", purrgo_fs_get_config_path());
        purrgo_config_save();
        return false;
    }

    /*
     * Стековый буфер конфигурации.
     */
    char buf[CONFIG_MAX_SIZE];

    memset(buf, 0, sizeof(buf));

    uint32_t bytes_read = purrgo_fs_read(
        file,
        (uint8_t*)buf,
        (uint32_t)(sizeof(buf) - 1)
    );

    purrgo_fs_close(file);

    if (bytes_read == sizeof(buf) - 1) {
        PURRGO_LOGW("Config file is larger than %u bytes: the tail is ignored\r\n", (unsigned)(sizeof(buf) - 1));
    }

    if (bytes_read == 0) {
        purrgo_config_init();
        purrgo_logger_set_mode(app_config.log_mode);
        return false;
    }

    /* Ключи, значения которых прочитаны и приняты (бит = индекс в s_cfg). */
    uint32_t seen = 0U;

    char* line = buf;

    while (*line) {
        char* end = line;

        /* Поиск конца строки. */
        while (*end && *end != '\n' && *end != '\r') {
            end++;
        }

        const bool is_eof = (*end == '\0');

        /* Временно превращаем конец строки в '\0'. */
        *end = '\0';

        /* Поиск разделителя KEY=VALUE. */
        char* delim = strchr(line, '=');

        if (delim) {
            *delim = '\0';

            const char* key = line;
            const char* val = delim + 1;
            const size_t i = cfg_find(key);

            if (i < CFG_COUNT) {
                if (cfg_apply(&s_cfg[i], val)) {
                    seen |= 1U << i;
                }
            }
            else if (strncmp(key, "LAYER_", 6) == 0) {
                /* Видимость слоёв карты: LAYER_<ключ>=0|1, любое ненулевое значение - включён. */
                const int id = layer_find(key + 6);

                if (id >= 0) {
                    const uint16_t bit = (uint16_t)(1u << id);

                    if (parse_int32(val) != 0) {
                        app_config.layers = (uint16_t)(app_config.layers | bit);
                    }
                    else {
                        app_config.layers = (uint16_t)(app_config.layers & ~bit);
                    }
                }
            }
            else {
                cfg_apply_legacy(key, val);
            }
        }

        if (is_eof) {
            break;
        }

        line = end + 1;

        /* Пропуск CR/LF между строками. */
        while (*line == '\n' || *line == '\r') {
            line++;
        }
    }

    /* Цель навигации задана, только если приняты и WPT_LAT, и WPT_LON. */
    if (app_config.wpt_valid &&
        (seen & ((1U << cfg_find("WPT_LAT")) | (1U << cfg_find("WPT_LON")))) !=
            ((1U << cfg_find("WPT_LAT")) | (1U << cfg_find("WPT_LON")))) {
        app_config.wpt_valid = false;
    }

    purrgo_utc_hint_set_floor(app_config.last_utc_epoch);

    /*
     * Применяем загруженный режим записи трека.
     */
    purrgo_logger_set_mode(app_config.log_mode);

    return true;
}

bool purrgo_config_save(void)
{
    /* Низкое питание: запись на карту остановлена (purrgo/supply.h), настройки остаются в RAM. */
    if (purrgo_supply_storage_blocked()) {
        PURRGO_LOGW("purrgo_config_save: skipped, SD writes stopped (low supply)\n\r");
        return false;
    }

    /* Актуальный центр карты попадает в LAST_LAT_1E7 / LAST_LON_1E7 при каждой записи файла. */
    if (s_presave_hook != NULL) {
        s_presave_hook();
    }

    /*
     * Последнее известное время: оценка по данным приёмника в этом сеансе (не меньше уже сохранённого).
     * Нет времени в сеансе - остаётся прежнее значение из файла, оно не затирается.
     */
    uint32_t utc_now;
    if (purrgo_utc_hint_estimate(&utc_now) && utc_now > app_config.last_utc_epoch) {
        app_config.last_utc_epoch = utc_now;
    }

    PURRGO_LOG(
        "Saving configuration to: %s\n\r",
        purrgo_fs_get_config_path()
    );

    /*
     * Атомарное сохранение: текст формируется заранее и пишется во
     * временный файл. Рабочий PURRGO.CFG заменяется только после того,
     * как временный файл полностью записан и синхронизирован.
     * Сбой питания или ошибка SD в середине записи оставляет старый
     * конфиг нетронутым.
     */
    char tmp_path[CONFIG_PATH_MAX];
    if (!config_make_tmp_path(tmp_path, sizeof(tmp_path))) {
        return false;
    }

    char buf[CONFIG_SAVE_MAX_SIZE];

    /*
     * Формируем текстовую конфигурацию: по строке KEY=значение на параметр таблицы s_cfg.
     */
    int len = 0;
    for (size_t i = 0; i < CFG_COUNT; i++) {
        len = cfg_append(buf, sizeof(buf), len, &s_cfg[i]);
    }

    /*
     * Слои карты: по строке LAYER_<ИМЯ>=0|1 на слой (текст для ручной правки).
     */
    for (int i = 0; len >= 0 && i < PURRGO_LAYER_COUNT; i++) {
        if ((size_t)len >= sizeof(buf)) {
            break;
        }
        const int n = purrgo_snprintf(
            buf + len,
            sizeof(buf) - (size_t)len,
            "LAYER_%s=%d\n",
            s_layers[i].key,
            purrgo_layer_on(app_config.layers, (purrgo_layer_t)i) ? 1 : 0
        );
        len = (n < 0) ? -1 : len + n;
    }

    /*
     * purrgo_snprintf() возвращает количество символов,
     * которое потребовалось бы записать без учёта '\0'.
     * Если len >= sizeof(buf), конфигурация была бы обрезана.
     */
    if (
        len < 0 ||
        (size_t)len >= sizeof(buf)
    ) {
        PURRGO_LOGE("purrgo_config_save: config does not fit buffer\n\r");
        return false;
    }

    purrgo_file_t* file = purrgo_fs_open(
        tmp_path,
        FS_WRITE_CREATE
    );

    if (!file) {
        PURRGO_LOGE(
            "purrgo_config_save: failed to open temporary file\n\r"
        );

        return false;
    }

    uint32_t written = purrgo_fs_write(
        file,
        (const uint8_t*)buf,
        (uint32_t)len
    );

    bool ok = (written == (uint32_t)len);

    if (ok) {
        ok = purrgo_fs_sync(file);
    }

    if (!purrgo_fs_close(file)) {
        ok = false;
    }

    if (!ok) {
        PURRGO_LOGE("purrgo_config_save: write error\n\r");
        return false;
    }

    if (!purrgo_fs_replace(tmp_path, purrgo_fs_get_config_path())) {
        PURRGO_LOGE("purrgo_config_save: replace error\n\r");
        return false;
    }

    return true;
}
