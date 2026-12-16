/*
 * Шаг 9.1.19: отключение и проба узлов при отказе (purrgo/hw_health.h, docs/fault-handling.md). Перенесено из
 * old-stm32-final:stm32/port/app/node_control.c.
 *
 *   SD       отключение: том сброшен, питание карты снято, до пробы карта не включается (port/fs_hal.c);
 *            проба: питание и монтирование, после пробы карта снова выключается;
 *   GNSS     отключение: EN = Low, UART в Hi-Z, VCC снят (purrgo_gnss_power_off()) и запрет включения
 *            (purrgo_gnss_set_disabled()); проба: запрет снят, включение с профилем навигации, дальше решает монитор связи
 *            (drv/gnss_link.c: заговорил - узел исправен, молчит 10 с - снова отключён);
 *   DISPLAY  отключение: после последней попытки показать причину панель прерывается и HAT уходит в сон
 *            (purrgo_eink_disable_on_fault()); восстановления нет до перезапуска прибора.
 *
 * Файлы трека и карты закрывает ядро (app_fsm.c: node_down()) до вызова.
 */
#include "purrgo/hw_health.h"

#include "purrgo/gnss_io.h"
#include "purrgo/logger.h"

#include "eink.h"
#include "fs_port.h"
#include "gnss_port.h"

void purrgo_platform_node_disable(purrgo_hw_t hw)
{
  switch (hw)
  {
    case PURRGO_HWF_SD:
      purrgo_fs_node_disable();
      break;
    case PURRGO_HWF_GNSS:
      purrgo_gnss_set_disabled(true);
      purrgo_gnss_power_off();
      break;
    case PURRGO_HWF_DISPLAY:
      purrgo_eink_disable_on_fault();
      break;
    default:
      break;
  }
  PURRGO_LOGW("NODE %s: switched off\r\n", purrgo_hw_name(hw));
}

bool purrgo_platform_node_probe(purrgo_hw_t hw)
{
  switch (hw)
  {
    case PURRGO_HWF_SD:
      return purrgo_fs_node_probe();   /* успех пробы сообщается purrgo_hw_fault_clear() внутри */
    case PURRGO_HWF_GNSS:
      purrgo_gnss_set_disabled(false);
      purrgo_gnss_power_on();          /* уже включён - ничего не делает; пошли данные - монитор связи сообщит "исправен" */
      return true;
    default:
      return false;
  }
}
