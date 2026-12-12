/*
 * Шаги 9.1.9-9.1.10: временные заглушки интерфейсов ядра, которых ещё нет в прошивке: конечный автомат ядра (app_main.c) тянет
 * за собой GNSS, звук, питание. Каждая заглушка заменяется настоящей реализацией в указанном шаге; файл удаляется в шаге
 * 9.1.17. Звук молчит без лога: щелчок приходит на каждую кнопку.
 */

#include "purrgo/battery.h"
#include "purrgo/gnss_io.h"
#include "purrgo/hw_health.h"
#include "purrgo/power.h"
#include "purrgo/sound.h"
#include "purrgo/supply.h"

#include "log.h"

/* Шаг 9.1.12-9.1.13: GNSS в этой проверке выключен, команды приёмнику некуда отправлять. */
bool purrgo_gnss_write(const uint8_t *data, uint16_t length)
{
  (void)data;
  (void)length;
  purrgo_log("STUB gnss_write (9.1.12)");
  return false;
}

void purrgo_gnss_restart_profile(purrgo_gnss_profile_t profile)
{
  purrgo_log("STUB gnss_restart_profile(%d) (9.1.12)", (int)profile);
}

void purrgo_gnss_set_profile(purrgo_gnss_profile_t profile)
{
  purrgo_log("STUB gnss_set_profile(%d) (9.1.12)", (int)profile);
}

/* Шаги 9.1.12 (GNSS), 9.1.16 (SD, дисплей): отключение узла после признанной неисправности и его проба. Сейчас узлы не
 * отключаются (отказы железа ядру сообщать некому), проба "удаётся". */
void purrgo_platform_node_disable(purrgo_hw_t hw)
{
  purrgo_log("STUB node_disable(%d) (9.1.16)", (int)hw);
}

bool purrgo_platform_node_probe(purrgo_hw_t hw)
{
  purrgo_log("STUB node_probe(%d) (9.1.16)", (int)hw);
  return true;
}

/* Шаг 9.1.16: PVD (просадка VDD при записи на SD). */
bool purrgo_platform_supply_low(void)
{
  return false;
}

/* Шаг 9.1.16: настоящий опрос батареи через АЦП. Здесь он невозможен: у drv/battery.h и include/purrgo/battery.h один
 * include guard и один тип purrgo_battery_t, вместе в одном файле они не включаются (драйвер переименуется в 9.1.16). */
uint16_t purrgo_platform_battery_pin_mv(void)
{
  return 0U;
}

bool purrgo_platform_ext_power_present(void)
{
  return false;
}

/* Шаг 9.1.17: звук. */
void purrgo_platform_sound_play(purrgo_sound_t sound, purrgo_sound_level_t level)
{
  (void)sound;
  (void)level;
}

void purrgo_platform_sound_stop(void)
{
}

/* Шаг 9.1.16: выключение. После заглушки МК продолжает работать (на экране итоговый кадр POWER OFF). */
void purrgo_platform_storage_unmount(void)
{
  purrgo_log("STUB storage_unmount (9.1.16)");
}

void purrgo_platform_enter_power_off(void)
{
  purrgo_log("STUB enter_power_off (9.1.16): продолжаем работу");
}
