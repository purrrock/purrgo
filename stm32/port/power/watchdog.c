#include "watchdog.h"

#include "main.h"
#include "purrgo/boot_guard.h"
#include "purrgo/logger.h"

/*
 * Регистры, переживающие сброс МК (TAMP, домен резервного питания; при снятии батарей обнуляются):
 *   BKP0R - счётчик аварийных перезапусков подряд (boot_guard.h);
 *   BKP1R - метка "перезапуск по HardFault/Error_Handler" (отличает его от обычного программного
 *           сброса после выключения по K1).
 */
#define BKP_GUARD        (TAMP->BKP0R)
#define BKP_FAULT        (TAMP->BKP1R)
#define FAULT_MARKER     0xFA17F00DUL

/* IWDG: предделитель /256 (PR = 6), LSI 32 кГц -> 125 Гц. */
#define IWDG_KEY_RELOAD  0xAAAAU
#define IWDG_KEY_ENABLE  0xCCCCU
#define IWDG_KEY_UNLOCK  0x5555U
#define IWDG_PR_DIV256   6U
#define IWDG_TICK_HZ     125U
#define IWDG_RELOAD      ((PURRGO_WDG_TIMEOUT_MS * IWDG_TICK_HZ) / 1000U)

#if (IWDG_RELOAD < 1U) || (IWDG_RELOAD > 4095U)
#error "PURRGO_WDG_TIMEOUT_MS: IWDG reload is out of range (1..4095 at /256, LSI 32 kHz: 8 ms..32.7 s)"
#endif

static volatile bool s_started;
static bool          s_healthy_done;
static uint32_t      s_boot_ms;

static void bkp_access(void)
{
    __HAL_RCC_PWR_CLK_ENABLE();
    HAL_PWR_EnableBkUpAccess();
    SET_BIT(RCC->APB3ENR, RCC_APB3ENR_RTCAPBEN);
    (void)READ_BIT(RCC->APB3ENR, RCC_APB3ENR_RTCAPBEN);   /* задержка включения тактирования */
}

bool purrgo_wdg_boot_check(void)
{
    purrgo_reset_kind_t kind = PURRGO_RESET_NORMAL;
    bool halt = false;
    const char* name = "normal";

    bkp_access();
    if (BKP_FAULT == FAULT_MARKER) {
        kind = PURRGO_RESET_FAULT;
        name = "HardFault/Error_Handler";
    } else if ((RCC->CSR & RCC_CSR_IWDGRSTF) != 0U) {
        kind = PURRGO_RESET_WATCHDOG;
        name = "WATCHDOG (MCU hang)";
    }
    BKP_FAULT = 0U;
    SET_BIT(RCC->CSR, RCC_CSR_RMVF);

    BKP_GUARD = purrgo_boot_guard_on_boot(BKP_GUARD, kind, &halt);
    s_boot_ms = HAL_GetTick();
    s_healthy_done = false;

    if (kind != PURRGO_RESET_NORMAL) {
        PURRGO_LOGE("BOOT: abnormal restart after %s, in a row: %u\r\n", name,
                    (unsigned)purrgo_boot_guard_count(BKP_GUARD));
    }
    if (halt) {
        PURRGO_LOGE("BOOT: too many abnormal restarts in a row, halting (switch the batteries off and on)\r\n");
    }
    return halt;
}

void purrgo_wdg_start(void)
{
#if PURRGO_WATCHDOG
#if PURRGO_WDG_FREEZE_IN_DEBUG && defined(__HAL_DBGMCU_FREEZE_IWDG)
    __HAL_DBGMCU_FREEZE_IWDG();
#endif
    IWDG->KR = IWDG_KEY_ENABLE;                 /* пуск; LSI включается аппаратно */
    IWDG->KR = IWDG_KEY_UNLOCK;
    IWDG->PR = IWDG_PR_DIV256;
    IWDG->RLR = IWDG_RELOAD;

    const uint32_t t0 = HAL_GetTick();

    while (IWDG->SR != 0U) {                    /* PVU/RVU/WVU: обновление через границу доменов LSI */
        if ((HAL_GetTick() - t0) > 200U) {
            break;                              /* значения применятся сами; ждать дольше незачем */
        }
    }
    IWDG->KR = IWDG_KEY_RELOAD;
    s_started = true;
    PURRGO_LOGI("WDG: IWDG started, timeout ~%u s\r\n", (unsigned)(PURRGO_WDG_TIMEOUT_MS / 1000U));
#endif
}

void purrgo_wdg_kick(void)
{
#if PURRGO_WATCHDOG
    if (s_started) {
        IWDG->KR = IWDG_KEY_RELOAD;
    }
#endif
}

void purrgo_wdg_service(uint32_t now_ms)
{
    purrgo_wdg_kick();
    if (!s_healthy_done && (uint32_t)(now_ms - s_boot_ms) >= (uint32_t)PURRGO_BOOT_GUARD_HEALTHY_MS) {
        s_healthy_done = true;
        BKP_GUARD = purrgo_boot_guard_on_healthy(BKP_GUARD);
    }
}

void purrgo_wdg_fault_reset(void)
{
    __disable_irq();
    bkp_access();
    BKP_FAULT = FAULT_MARKER;
    NVIC_SystemReset();
    for (;;) {
    }
}
