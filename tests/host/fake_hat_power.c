/*
 * Заглушка hat_power.c для host-тестов display_eink.c: помнит, спит ли HAT, и считает переходы.
 * Потерю RAM контроллера модель панели не воспроизводит: проверяется порядок вызовов и ветки автомата.
 */
#include "hat_power.h"

static bool s_asleep;
static int  s_sleeps, s_wakes;

/* Тест может подписаться на момент сна HAT (например, проверить, что аналог панели уже выключен). */
void (*fake_hat_sleep_hook)(void);

void purrgo_hat_sleep_lines(void)
{
    if (!s_asleep) {
        if (fake_hat_sleep_hook) { fake_hat_sleep_hook(); }
        s_asleep = true;
        s_sleeps++;
    }
}

void purrgo_hat_wake_lines(void)
{
    if (s_asleep) { s_asleep = false; s_wakes++; }
}

bool purrgo_hat_asleep(void) { return s_asleep; }

int fake_hat_sleeps(void) { return s_sleeps; }
int fake_hat_wakes(void)  { return s_wakes; }
