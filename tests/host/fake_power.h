#ifndef FAKE_POWER_H
#define FAKE_POWER_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "purrgo/sound.h"
#include "purrgo/hw_fault.h"
/*
 * Тестовые платформенные хуки выключения (purrgo_platform_storage_unmount,
 * purrgo_platform_enter_power_off): запоминают порядок вызовов и не завершают процесс.
 */
void fake_power_reset(void);
/* probe вызывается из purrgo_platform_storage_unmount() - там тест проверяет состояние. */
void fake_power_set_unmount_probe(void (*probe)(void));
int fake_power_unmount_calls(void);
int fake_power_off_calls(void);
/* Порядковые номера вызовов (с 1; 0 - не вызывалась) для проверки очерёдности. */
int fake_power_unmount_seq(void);
int fake_power_off_seq(void);
/* Вызовы purrgo_gnss_power_off() и порядковый номер последнего вызова. */
int fake_power_gnss_off_calls(void);
int fake_power_gnss_off_seq(void);
/* Вызовы purrgo_gnss_power_on() и порядковый номер последнего вызова. */
int fake_power_gnss_on_calls(void);
int fake_power_gnss_on_seq(void);
/* Напряжение на выводе АЦП, которое вернёт purrgo_platform_battery_pin_mv() (по умолчанию 0). */
void fake_power_set_battery_pin_mv(uint16_t mv);
/* Сколько раз ядро вызвало purrgo_platform_battery_pin_mv() (АЦП) с fake_power_reset(). */
int fake_power_battery_pin_calls(void);

/*
 * Напряжение на выводе АЦП, при котором purrgo_battery_pack_mv_from_pin() даст
 * (с точностью до округления) pack_mv. Учитывает делитель и поправку из
 * hardware_config.h, поэтому тесты не зависят от калибровки конкретного экземпляра.
 */
uint16_t fake_power_pin_for_pack_mv(uint32_t pack_mv);
/* Низкое напряжение питания, которое вернёт purrgo_platform_supply_low() (по умолчанию false). */
void fake_power_set_supply_low(bool low);
/* Что вернёт purrgo_platform_ext_power_present() (питание 5 В через ORing; по умолчанию false). */
void fake_power_set_ext_power(bool present);

/*
 * Звуковые сигналы, которые ядро передало платформе (purrgo_platform_sound_play()):
 * общее число, число по виду и последний. fake_power_reset() их тоже очищает.
 */
void fake_sound_reset(void);
int fake_sound_total(void);
int fake_sound_count(purrgo_sound_t sound);
purrgo_sound_t fake_sound_last(void);
purrgo_sound_level_t fake_sound_last_level(void);   /* громкость последнего сигнала */
int fake_sound_stops(void);                          /* число purrgo_platform_sound_stop() */

/* Вызовы purrgo_gnss_set_profile(): число вызовов и последний профиль (purrgo_gnss_profile_t). */
int fake_gnss_profile_calls(void);
int fake_gnss_profile_last(void);
/* Вызовы purrgo_gnss_restart_profile() (цикл по EN) и профиль последнего вызова. */
int fake_gnss_restart_calls(void);
int fake_gnss_restart_profile(void);

/*
 * Команды, отправленные ядром приёмнику через purrgo_gnss_write() (сброс одометра,
 * опрос версии). fake_power_reset() их тоже очищает.
 */
void fake_gnss_tx_reset(void);
void fake_gnss_tx_set_fail(bool fail);   /* purrgo_gnss_write() вернёт false */
int fake_gnss_tx_frames(void);           /* число успешных вызовов */
const uint8_t *fake_gnss_tx_data(size_t *len);

/* Вызовы purrgo_platform_node_disable()/probe() по узлам (hw_health.h); результат пробы по умолчанию true. */
int fake_node_disable_calls(purrgo_hw_t hw);
int fake_node_probe_calls(purrgo_hw_t hw);
void fake_node_set_probe_result(bool ok);
/* Что делает "узел" во время пробы: тест сам зовёт purrgo_hw_fault()/purrgo_hw_fault_clear(). */
void fake_node_set_probe_cb(void (*cb)(purrgo_hw_t));
#endif
