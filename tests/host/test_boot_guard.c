/*
 * Защита от цикла перезагрузок (purrgo/boot_guard.h): счётчик аварийных перезапусков подряд
 * (сторожевой таймер, HardFault) останавливает прибор на третьем; нормальный перезапуск и
 * работа без сброса обнуляют счётчик; мусор в регистре - счётчик ноль.
 */
#include "purrgo/boot_guard.h"
#include "test_common.h"

int main(void)
{
    bool halt = true;
    uint32_t reg = 0xDEADBEEF;   /* регистр после подачи питания: метки нет */

    CHECK(purrgo_boot_guard_count(reg) == 0);
    reg = purrgo_boot_guard_on_boot(reg, PURRGO_RESET_NORMAL, &halt);
    CHECK(!halt);
    CHECK(purrgo_boot_guard_count(reg) == 0);

    /* Зависание: сброс сторожевым таймером. */
    reg = purrgo_boot_guard_on_boot(reg, PURRGO_RESET_WATCHDOG, &halt);
    CHECK(!halt && purrgo_boot_guard_count(reg) == 1);
    reg = purrgo_boot_guard_on_boot(reg, PURRGO_RESET_FAULT, &halt);
    CHECK(!halt && purrgo_boot_guard_count(reg) == 2);
    reg = purrgo_boot_guard_on_boot(reg, PURRGO_RESET_WATCHDOG, &halt);
    CHECK(halt);
    CHECK(purrgo_boot_guard_count(reg) == PURRGO_BOOT_GUARD_MAX);

    /* Нормальный запуск (K1 после выключения, кнопка сброса) счётчик обнуляет. */
    reg = purrgo_boot_guard_on_boot(reg, PURRGO_RESET_NORMAL, &halt);
    CHECK(!halt && purrgo_boot_guard_count(reg) == 0);

    /* Прибор проработал без сброса: счётчик ноль, редкие зависания раз в несколько часов не копятся. */
    reg = purrgo_boot_guard_on_boot(reg, PURRGO_RESET_WATCHDOG, &halt);
    reg = purrgo_boot_guard_on_boot(reg, PURRGO_RESET_WATCHDOG, &halt);
    CHECK(purrgo_boot_guard_count(reg) == 2);
    reg = purrgo_boot_guard_on_healthy(reg);
    CHECK(purrgo_boot_guard_count(reg) == 0);
    reg = purrgo_boot_guard_on_boot(reg, PURRGO_RESET_WATCHDOG, &halt);
    CHECK(!halt && purrgo_boot_guard_count(reg) == 1);

    /* Счётчик не переполняется, NULL вместо halt допустим. */
    for (int i = 0; i < 400; i++) { reg = purrgo_boot_guard_on_boot(reg, PURRGO_RESET_FAULT, NULL); }
    CHECK(purrgo_boot_guard_count(reg) == 255);

    /* Метка есть, счётчик - мусор больше 255: ограничивается. */
    CHECK(purrgo_boot_guard_count((reg & 0xFFFF0000u) | 0xFFFFu) == 255);
    return test_finish("test_boot_guard");
}
