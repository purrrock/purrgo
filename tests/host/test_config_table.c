/*
 * Host-тесты табличного разбора и записи PURRGO.CFG (таблица s_cfg в config.c):
 *   - файл с умолчаниями: ключи, порядок и формат значений не меняются;
 *   - круговой обмен: запись, затем чтение возвращают те же значения во всех полях таблицы;
 *   - неверные значения (вне диапазона, не число, путь в имени файла, мусор вместо времени)
 *     игнорируются, остаётся значение по умолчанию;
 *   - цель навигации действует только при WPT_SET=1 и принятых WPT_LAT и WPT_LON;
 *   - устаревший POI_ENABLED, неизвестные ключи и слои LAYER_*;
 *   - строка длиннее поля отвергается целиком, поле не обрезается.
 */
#include <string.h>
#include "purrgo/config.h"
#include "fake_fs.h"
#include "fake_power.h"
#include "test_common.h"

uint32_t purrgo_system_time_ms(void) { return 0; }

static const char* CFG = "PURRGO.CFG";

static const char* cfg_text(void)
{
    uint32_t n;
    return (const char*)fake_fs_data(CFG, &n);
}

static void load_text(const char* text)
{
    fake_fs_reset();
    fake_fs_put(CFG, text);
    CHECK(purrgo_config_load());
}

static void test_default_file(void)
{
    fake_fs_reset();
    purrgo_config_init();
    CHECK(purrgo_config_save());

    const char* t = cfg_text();
    CHECK(t != NULL);
    CHECK(strstr(t, "TZ_MIN=180\nMAP_DIR=") == t);
    CHECK(strstr(t, "\nROUTE_FILE=\nROUTE_SRC=0\nLAST_LAT_1E7=537135000\nLAST_LON_1E7=284199000\n"
                    "LAST_UTC=\nPOI_MODE=2\nLOG_MODE=0\nMAP_DETAILS=1\nPOWER_SRC=2\nSD_LOG=0\nSOUND=0\n"
                    "BOOK_FILE=\nBOOK_CRC=00000000\nBOOK_PAGE=0\nWPT_SET=0\nWPT_LAT=0\nWPT_LON=0\nWPT_NAME=\n"
                    "LAYER_LANDUSE=1\n") != NULL);
    CHECK(strstr(t, "LAYER_ROUTE=0\nLAYER_WAYPOINT=0\nLAYER_TRACK=1\n") != NULL);
    CHECK(app_config.backlight_on);
}

static void test_round_trip(void)
{
    load_text("TZ_MIN=-300\nMAP_DIR=0:/PURRGO/MAPS/abc\nROUTE_FILE=r.gpx\nROUTE_SRC=1\n"
              "LAST_LAT_1E7=-123\nLAST_LON_1E7=1799999999\nLAST_UTC=2026-11-25T10:20:30Z\n"
              "POI_MODE=1\nLOG_MODE=2\nMAP_DETAILS=0\nPOWER_SRC=3\nSD_LOG=1\nSOUND=2\n"
              "BOOK_FILE=b.pgb\nBOOK_CRC=DEADbeef\nBOOK_PAGE=77\n"
              "WPT_SET=1\nWPT_LAT=500000000\nWPT_LON=-5\nWPT_NAME=Home\nLAYER_ROADS=0\nLAYER_ROUTE=1\n");

    CHECK(app_config.tz_offset_minutes == -300);
    CHECK(strcmp(app_config.map_dir, "0:/PURRGO/MAPS/abc") == 0);
    CHECK(strcmp(app_config.route_file, "r.gpx") == 0);
    CHECK(app_config.route_from_tracks);
    CHECK(app_config.last_lat_1e7 == -123 && app_config.last_lon_1e7 == 1799999999);
    CHECK(app_config.last_utc_epoch != 0U);
    CHECK(app_config.poi_mode == PURRGO_POI_MODE_CIRCLES);
    CHECK(app_config.log_mode == LOGGER_MODE_OFF);
    CHECK(app_config.map_details == PURRGO_MAP_DETAILS_LOW);
    CHECK((int)app_config.power_source == 3);
    CHECK(app_config.sd_log);
    CHECK((int)app_config.sound_level == 2);
    CHECK(strcmp(app_config.book_file, "b.pgb") == 0);
    CHECK(app_config.book_crc32 == 0xDEADBEEFu && app_config.book_page == 77U);
    CHECK(app_config.wpt_valid && app_config.wpt_lat_1e7 == 500000000 && app_config.wpt_lon_1e7 == -5);
    CHECK(strcmp(app_config.wpt_name, "Home") == 0);
    CHECK(!purrgo_layer_on(app_config.layers, PURRGO_LAYER_ROADS));
    CHECK(purrgo_layer_on(app_config.layers, PURRGO_LAYER_ROUTE));

    const purrgo_config_t before = app_config;
    CHECK(purrgo_config_save());
    CHECK(strstr(cfg_text(), "BOOK_CRC=DEADBEEF\n") != NULL);
    CHECK(strstr(cfg_text(), "LAST_UTC=2026-11-25T10:20:30Z\n") != NULL);
    CHECK(purrgo_config_load());
    CHECK(memcmp(&before, &app_config, sizeof before) == 0);
}

static void test_invalid_values(void)
{
    load_text("TZ_MIN=9999\nROUTE_FILE=../x\nBOOK_FILE=.h\nSD_LOG=2\nROUTE_SRC=2\nMAP_DETAILS=7\n"
              "POI_MODE=3\nLOG_MODE=-1\nPOWER_SRC=99\nSOUND=3\nBOOK_PAGE=-1\nBOOK_CRC=zz\n"
              "LAST_UTC=bad\nLAST_LAT_1E7=900000001\nMAP_DIR=a/../b\n");

    CHECK(app_config.tz_offset_minutes == 180);
    CHECK(app_config.route_file[0] == '\0' && app_config.book_file[0] == '\0');
    CHECK(!app_config.sd_log && !app_config.route_from_tracks);
    CHECK(app_config.map_details == PURRGO_MAP_DETAILS_HIGH);
    CHECK(app_config.poi_mode == PURRGO_POI_MODE_ICONS);
    CHECK(app_config.log_mode == LOGGER_MODE_STANDARD);
    CHECK(app_config.power_source == PURRGO_POWER_SRC_DEFAULT);
    CHECK(app_config.sound_level == PURRGO_SOUND_LEVEL_OFF);
    CHECK(app_config.book_page == 0U && app_config.book_crc32 == 0U);
    CHECK(app_config.last_utc_epoch == 0U);
    CHECK(app_config.last_lat_1e7 == 537135000);
    CHECK(strstr(app_config.map_dir, "..") == NULL);

    /* Границы диапазонов принимаются. */
    load_text("TZ_MIN=-720\nLAST_LAT_1E7=-900000000\nLAST_LON_1E7=1800000000\n");
    CHECK(app_config.tz_offset_minutes == -720);
    CHECK(app_config.last_lat_1e7 == -900000000 && app_config.last_lon_1e7 == 1800000000);
    load_text("TZ_MIN=840\n");
    CHECK(app_config.tz_offset_minutes == 840);
}

static void test_waypoint_needs_all_keys(void)
{
    load_text("WPT_SET=1\nWPT_LAT=1\n");
    CHECK(!app_config.wpt_valid);

    load_text("WPT_SET=1\nWPT_LON=1\n");
    CHECK(!app_config.wpt_valid);

    /* Одна из координат вне диапазона: цель не задана. */
    load_text("WPT_SET=1\nWPT_LAT=1\nWPT_LON=1900000000\n");
    CHECK(!app_config.wpt_valid);

    load_text("WPT_LAT=1\nWPT_LON=1\n");
    CHECK(!app_config.wpt_valid);

    load_text("WPT_LAT=1\nWPT_LON=2\nWPT_SET=1\n");
    CHECK(app_config.wpt_valid && app_config.wpt_lat_1e7 == 1 && app_config.wpt_lon_1e7 == 2);

    load_text("WPT_SET=1\nWPT_LAT=1\nWPT_LON=2\nWPT_SET=0\n");
    CHECK(!app_config.wpt_valid);
}

static void test_legacy_unknown_layers(void)
{
    load_text("POI_ENABLED=0\n");
    CHECK(app_config.poi_mode == PURRGO_POI_MODE_NO);
    load_text("POI_ENABLED=1\n");
    CHECK(app_config.poi_mode == PURRGO_POI_MODE_CIRCLES);
    /* Порядок строк: последняя побеждает. */
    load_text("POI_ENABLED=0\nPOI_MODE=2\n");
    CHECK(app_config.poi_mode == PURRGO_POI_MODE_ICONS);
    load_text("POI_MODE=2\nPOI_ENABLED=0\n");
    CHECK(app_config.poi_mode == PURRGO_POI_MODE_NO);

    /* Неизвестные ключи, строки без '=' и CRLF не мешают. */
    load_text("NO_SUCH_KEY=1\r\nrubbish line\r\nTZ_MIN=60\r\nLAYER_NOPE=1\r\n");
    CHECK(app_config.tz_offset_minutes == 60);
    CHECK(app_config.layers == purrgo_layers_default());

    load_text("LAYER_ROADS=0\nLAYER_ROADS=1\nLAYER_WATER=0\n");
    CHECK(purrgo_layer_on(app_config.layers, PURRGO_LAYER_ROADS));
    CHECK(!purrgo_layer_on(app_config.layers, PURRGO_LAYER_WATER));
}

static void test_long_strings(void)
{
    char text[600];
    char name[PURRGO_ROUTE_NAME_MAX + 8];

    memset(name, 'a', sizeof name);
    name[PURRGO_ROUTE_NAME_MAX] = '\0';              /* длина равна размеру поля - с '\0' не помещается */
    strcpy(text, "ROUTE_FILE=");
    strcat(text, name);
    strcat(text, "\n");
    load_text(text);
    CHECK(app_config.route_file[0] == '\0');

    name[PURRGO_ROUTE_NAME_MAX - 1] = '\0';          /* максимальная длина, которая помещается */
    strcpy(text, "ROUTE_FILE=");
    strcat(text, name);
    strcat(text, "\n");
    load_text(text);
    CHECK(strlen(app_config.route_file) == PURRGO_ROUTE_NAME_MAX - 1U);

    CHECK(purrgo_config_save());
    CHECK(strstr(cfg_text(), name) != NULL);
}

int main(void)
{
    test_default_file();
    test_round_trip();
    test_invalid_values();
    test_waypoint_needs_all_keys();
    test_legacy_unknown_layers();
    test_long_strings();
    return test_finish("test_config_table");
}
