/*
 * Временные заглушки интерфейсов ядра, которых ещё нет в прошивке: отключение и проба узлов. Настоящая реализация и
 * удаление файла - шаг 9.1.18.
 */

#include "purrgo/hw_health.h"

#include "log.h"

/* Шаг 9.1.18: отключение узла после признанной неисправности и его проба. Сейчас узлы не
 * отключаются (отказы железа ядру сообщать некому), проба "удаётся". */
void purrgo_platform_node_disable(purrgo_hw_t hw)
{
  purrgo_log("STUB node_disable(%d) (9.1.18)", (int)hw);
}

bool purrgo_platform_node_probe(purrgo_hw_t hw)
{
  purrgo_log("STUB node_probe(%d) (9.1.18)", (int)hw);
  return true;
}
