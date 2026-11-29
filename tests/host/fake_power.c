/*
 * Тестовые платформенные хуки выключения (замена src/platform/pc/power_pc.c,
 * который завершает процесс).
 */
#include "purrgo/power.h"
#include "purrgo/battery.h"
#include "purrgo/hardware_config.h"
#include "purrgo/supply.h"
#include "purrgo/gnss_io.h"
#include "purrgo/sound.h"
#include "purrgo/hw_health.h"
#include "fake_power.h"
#include <stddef.h>
#include <string.h>

static int s_seq, s_unmount_calls, s_off_calls, s_unmount_seq, s_off_seq;
static int s_gnss_off_calls, s_gnss_off_seq, s_gnss_on_calls, s_gnss_on_seq;
static void (*s_probe)(void);
static uint16_t s_battery_pin_mv;
static int s_battery_pin_calls;
static bool s_supply_low;
static bool s_ext_power;
static int s_gnss_profile_calls, s_gnss_profile_last;
static int s_gnss_restart_calls, s_gnss_restart_profile;

/* Платформенный хук звука: записывает сигналы, которые ядро попросило сыграть. */
static int s_sound_total, s_sound_count[PURRGO_SOUND_COUNT], s_sound_stops;
static purrgo_sound_t s_sound_last;
static purrgo_sound_level_t s_sound_last_level;
void fake_sound_reset(void)
{
    s_sound_total = 0;
    s_sound_last = PURRGO_SOUND_NONE;
    s_sound_last_level = PURRGO_SOUND_LEVEL_OFF;
    s_sound_stops = 0;
    for (int i = 0; i < (int)PURRGO_SOUND_COUNT; i++) { s_sound_count[i] = 0; }
}
int fake_sound_total(void) { return s_sound_total; }
int fake_sound_count(purrgo_sound_t sound) { return s_sound_count[sound]; }
purrgo_sound_t fake_sound_last(void) { return s_sound_last; }
purrgo_sound_level_t fake_sound_last_level(void) { return s_sound_last_level; }
int fake_sound_stops(void) { return s_sound_stops; }
void purrgo_platform_sound_play(purrgo_sound_t sound, purrgo_sound_level_t level)
{
    s_sound_total++;
    s_sound_count[sound]++;
    s_sound_last = sound;
    s_sound_last_level = level;
}
void purrgo_platform_sound_stop(void)
{
    s_sound_stops++;
}

/* Хуки отключения и пробы узлов (hw_health.h): записывают вызовы. */
static int s_node_disable[PURRGO_HWF_COUNT], s_node_probe[PURRGO_HWF_COUNT];
static bool s_node_probe_result = true;
static void (*s_node_probe_cb)(purrgo_hw_t);
int fake_node_disable_calls(purrgo_hw_t hw) { return s_node_disable[hw]; }
int fake_node_probe_calls(purrgo_hw_t hw) { return s_node_probe[hw]; }
void fake_node_set_probe_result(bool ok) { s_node_probe_result = ok; }
void fake_node_set_probe_cb(void (*cb)(purrgo_hw_t)) { s_node_probe_cb = cb; }
void purrgo_platform_node_disable(purrgo_hw_t hw) { s_node_disable[hw]++; }
bool purrgo_platform_node_probe(purrgo_hw_t hw)
{
    s_node_probe[hw]++;
    if (s_node_probe_cb != NULL) { s_node_probe_cb(hw); }
    return s_node_probe_result;
}

void fake_power_reset(void)
{
    memset(s_node_disable, 0, sizeof s_node_disable);
    memset(s_node_probe, 0, sizeof s_node_probe);
    s_node_probe_result = true;
    s_node_probe_cb = NULL;
    s_seq = s_unmount_calls = s_off_calls = s_unmount_seq = s_off_seq = 0;
    s_gnss_off_calls = s_gnss_off_seq = 0;
    s_gnss_on_calls = s_gnss_on_seq = 0;
    s_gnss_profile_calls = 0;
    s_gnss_profile_last = (int)PURRGO_GNSS_PROFILE_NAV;
    s_gnss_restart_calls = 0;
    s_gnss_restart_profile = (int)PURRGO_GNSS_PROFILE_NAV;
    s_probe = NULL;
    fake_sound_reset();
    s_battery_pin_mv = 0;
    s_battery_pin_calls = 0;
    s_supply_low = false;
    s_ext_power = false;
    fake_gnss_tx_reset();
}
void fake_power_set_unmount_probe(void (*probe)(void)) { s_probe = probe; }
int fake_power_unmount_calls(void) { return s_unmount_calls; }
int fake_power_off_calls(void) { return s_off_calls; }
int fake_power_unmount_seq(void) { return s_unmount_seq; }
int fake_power_off_seq(void) { return s_off_seq; }
int fake_power_gnss_off_calls(void) { return s_gnss_off_calls; }
int fake_power_gnss_off_seq(void) { return s_gnss_off_seq; }
int fake_power_gnss_on_calls(void) { return s_gnss_on_calls; }
int fake_power_gnss_on_seq(void) { return s_gnss_on_seq; }

int fake_gnss_profile_calls(void) { return s_gnss_profile_calls; }
int fake_gnss_profile_last(void) { return s_gnss_profile_last; }
int fake_gnss_restart_calls(void) { return s_gnss_restart_calls; }
int fake_gnss_restart_profile(void) { return s_gnss_restart_profile; }

/* Замена purrgo_gnss_set_profile() платформенного gnss_io.c: запоминает вызовы. */
void purrgo_gnss_set_profile(purrgo_gnss_profile_t profile)
{
    s_gnss_profile_calls++;
    s_gnss_profile_last = (int)profile;
}

/* Замена purrgo_gnss_restart_profile() платформенного gnss_io.c: запоминает вызовы и профиль. */
void purrgo_gnss_restart_profile(purrgo_gnss_profile_t profile)
{
    s_gnss_restart_calls++;
    s_gnss_restart_profile = (int)profile;
}

/* Замена purrgo_gnss_power_on/off() из платформенного gnss_io.c (в host-тесты он не входит). */
void purrgo_gnss_power_on(void)
{
    s_gnss_on_calls++;
    s_gnss_on_seq = ++s_seq;
}
void purrgo_gnss_power_off(void)
{
    s_gnss_off_calls++;
    s_gnss_off_seq = ++s_seq;
}

/*
 * Замена purrgo_gnss_write() платформенного gnss_io.c: записывает отправленные команды
 * (проверка сброса одометра и опроса версии) и позволяет имитировать отказ передачи.
 */
static uint8_t s_gnss_tx[256];
static size_t s_gnss_tx_len;
static int s_gnss_tx_frames;
static bool s_gnss_tx_fail;

void fake_gnss_tx_reset(void) { s_gnss_tx_len = 0; s_gnss_tx_frames = 0; s_gnss_tx_fail = false; }
void fake_gnss_tx_set_fail(bool fail) { s_gnss_tx_fail = fail; }
int fake_gnss_tx_frames(void) { return s_gnss_tx_frames; }
const uint8_t *fake_gnss_tx_data(size_t *len) { *len = s_gnss_tx_len; return s_gnss_tx; }

bool purrgo_gnss_write(const uint8_t *data, uint16_t length)
{
    if (s_gnss_tx_fail || data == NULL) {
        return false;
    }
    if (s_gnss_tx_len + length <= sizeof s_gnss_tx) {
        memcpy(&s_gnss_tx[s_gnss_tx_len], data, length);
        s_gnss_tx_len += length;
    }
    s_gnss_tx_frames++;
    return true;
}

void purrgo_platform_storage_unmount(void)
{
    s_unmount_calls++;
    s_unmount_seq = ++s_seq;
    if (s_probe) { s_probe(); }
}

void purrgo_platform_enter_power_off(void)
{
    s_off_calls++;
    s_off_seq = ++s_seq;
}

void fake_power_set_battery_pin_mv(uint16_t mv) { s_battery_pin_mv = mv; }
uint16_t purrgo_platform_battery_pin_mv(void) { s_battery_pin_calls++; return s_battery_pin_mv; }
int fake_power_battery_pin_calls(void) { return s_battery_pin_calls; }

void fake_power_set_supply_low(bool low) { s_supply_low = low; }
bool purrgo_platform_supply_low(void) { return s_supply_low; }
void fake_power_set_ext_power(bool present) { s_ext_power = present; }
bool purrgo_platform_ext_power_present(void) { return s_ext_power; }
uint16_t fake_power_pin_for_pack_mv(uint32_t pack_mv)
{
    const uint64_t num = (uint64_t)pack_mv * 1000u * PURRGO_HW_BATT_DIV_R_BOTTOM_OHM;
    const uint64_t den = (uint64_t)PURRGO_HW_BATT_CAL_PERMILLE
        * (PURRGO_HW_BATT_DIV_R_TOP_OHM + PURRGO_HW_BATT_DIV_R_BOTTOM_OHM);
    return (uint16_t)((num + den / 2u) / den);
}
