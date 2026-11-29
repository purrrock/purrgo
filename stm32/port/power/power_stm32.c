/*
 * Платформенные хуки выключения STM32U585. Последовательность шагов (экран,
 * логгер, конфиг, карта, дисплей) живёт в ядре: purrgo_system_power_off()
 * в src/core/power/power.c.
 */
#include "purrgo/power.h"
#include "purrgo/logger.h"
#include "stop_mode.h"
#include "sd_card.h"
#include "main.h"
#include "ff.h"

void purrgo_platform_storage_unmount(void)
{
    /*
     * Файлы закрыты ядром (power.c). Дожидаемся конца внутренней записи карты,
     * размонтируем ФС и снимаем питание карты (с ключом SD_PWR; без него карта
     * остаётся запитанной, но не выбрана): после этого карту можно потерять.
     */
    purrgo_sd_power_down();
    PURRGO_LOG("FatFs dismount\r\n");
}

/* Ждать отпускания K1 (таймаут 3 с) и дребезга: вход в сон с нажатой кнопкой не будит. */
static void wait_k1_release(void)
{
    const uint32_t t0 = HAL_GetTick();
    while ((HAL_GPIO_ReadPin(K1_GPIO_Port, K1_Pin) == GPIO_PIN_RESET) &&
           ((HAL_GetTick() - t0) < 3000U))
    {
    }
    HAL_Delay(30U);   /* дребезг отпускания */
}

/*
 * POWER OFF: Stop 2, будит только K1 (спад), после пробуждения - сброс МК. Выводы в Stop 2 сохраняют
 * уровни (GNSS_EN, SD_PWR, линии дисплея), PWR-подтяжки не нужны. Ток: docs/measurements.
 */
void purrgo_platform_enter_power_off(void)
{
    wait_k1_release();
    purrgo_stop2_power_off();   /* не возвращается */
}
