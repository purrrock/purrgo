#include "purrgo/power.h"
#include "purrgo/app_ui.h"
#include "purrgo/config.h"
#include "purrgo/display_hal.h"
#include "purrgo/gnss_io.h"
#include "purrgo/logger.h"
#include "purrgo/map.h"
#include "purrgo/sound.h"
#include "purrgo/track_logger.h"

#include <stdbool.h>

void purrgo_system_power_off(void)
{
    PURRGO_LOG("Powering off...\n\r");

    /*
     * 0. Оборвать звучащий сигнал. Дальше идут секунды блокирующей работы (SD, e-ink), главный
     * цикл не крутится и сам звук не остановит: излучатель пищал бы до самого сна.
     */
    purrgo_sound_stop();

    /*
     * 1. Финальный экран: последняя карта с треком и маркером и инверсные
     * строки "POWER OFF". Рисуется во framebuffer ДО остановки логгера
     * (трек - в его RAM-буфере) и до размонтирования SD (с неё читается
     * карта). На дисплей экран уходит позже, после сохранения данных:
     * полный refresh e-ink занимает секунды, а данные важнее.
     */
    const bool power_off_screen = purrgo_app_ui_render_power_off();

    /* 2. Остановить запись трека: сброс буфера и закрытие файла. */
    purrgo_logger_stop();

    /*
     * 3. Выключить GNSS по EN. Трек уже закрыт, а дальше идут сохранение
     * данных и медленный refresh e-ink: приёмнику незачем работать всё это время.
     */
    purrgo_gnss_power_off();

    /* 4. Сохранить конфигурацию (временный файл, sync, replace). */
    (void)purrgo_config_save();

    /* 5. Закрыть файлы карты: освободить структуры ФС до размонтирования. */
    purrgo_map_shutdown();

    /*
     * 5a. Дописать и закрыть лог на SD (если включён), с отметкой о выключении. Позже карта
     * размонтируется, так что последние сообщения иначе остались бы в RAM.
     */
    purrgo_logger_sd_shutdown();

    /* 6. Размонтировать носитель (платформа). */
    purrgo_platform_storage_unmount();

    /*
     * 7. Вывести финальный экран (на e-ink изображение остаётся без питания)
     * и перевести дисплей в спящий режим.
     */
    if (power_off_screen) {
        display_refresh();
        PURRGO_LOG("Power-off screen shown\r\n");
    }
    display_sleep();
    PURRGO_LOG("Display off\r\n");

    /* 8. Низкое энергопотребление (платформа). На железе не возвращается. Звук ещё раз
     * останавливаем явно: в сон нельзя уходить с запущенным ШИМ излучателя. */
    purrgo_sound_stop();
    purrgo_platform_enter_power_off();
}
