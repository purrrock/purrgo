/*
 * Отключение и проба узлов при отказе (purrgo/hw_health.h, docs/fault-handling.md).
 *
 *   SD      отключение: питание карты снято (purrgo_sd_power_down(): явное отключение, карта сама не
 *           включится и не монтируется при вставке); проба: питание и монтирование.
 *   GNSS    отключение: EN = Low, UART в Hi-Z (purrgo_gnss_power_off()) и запрет включения
 *           (gnss_disable.h); проба: запрет снят, включение с профилем навигации.
 *   DISPLAY отключение: после последней попытки показать причину панель прерывается и HAT уходит в сон
 *           (display_eink_disable_on_fault()); восстановления нет до перезапуска прибора.
 *
 * Файлы трека и карты закрывает ядро (app_fsm.c) до вызова.
 */
#include "purrgo/hw_health.h"

#include "purrgo/gnss_io.h"
#include "purrgo/logger.h"
#include "display_eink.h"
#include "gnss_disable.h"
#include "sd_card.h"

void purrgo_platform_node_disable(purrgo_hw_t hw)
{
    switch (hw)
    {
    case PURRGO_HWF_SD:
        purrgo_sd_power_down();
        break;
    case PURRGO_HWF_GNSS:
        purrgo_gnss_set_disabled(true);
        purrgo_gnss_power_off();
        break;
    case PURRGO_HWF_DISPLAY:
        display_eink_disable_on_fault();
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
        return purrgo_sd_power_up();   /* успех монтирования сообщает purrgo_hw_fault_clear() */
    case PURRGO_HWF_GNSS:
        purrgo_gnss_set_disabled(false);
        purrgo_gnss_power_on();        /* уже включён - ничего не делает; пошли данные - монитор сообщит "исправен" */
        return true;
    default:
        return false;
    }
}
