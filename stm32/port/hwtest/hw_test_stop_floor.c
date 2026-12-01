/*
 * Аппаратный тест STOP_FLOOR (-DPURRGO_HW_TEST=STOP_FLOOR, см. hw_test.h).
 *
 * Вопрос: из чего складывается ток POWER OFF (Stop 2, будит только K1) и что можно выключить, чтобы он
 * упал. Тест воспроизводит состояние устройства перед уходом в Stop 2 при POWER OFF (карта запаркована,
 * PVD включён, GNSS выключен по EN, HAT спит, зуммер в Low, SRDAMR как в purrgo_stop2_init()), и дальше по
 * шагам НАКОПИТЕЛЬНО выключает лишнее. На каждом шаге МК уходит в сон и спит, пока не нажата K1 (PA0).
 * Ток замеряйте мультиметром в разрыве питания, пока МК спит; нажатие K1 - переход к следующему шагу.
 *
 *   1  BASE      как сейчас: Stop 2, всё как после purrgo_system_power_off()
 *   2  USART1    USART1 выключен (HAL_UART_DeInit: тактирование снято, PA9/PA10 в analog)
 *   3  GNSS      LPDMA1 и LPUART1 без тактирования, биты автономного режима SRDAMR (LPUART1, LPDMA1, SRAM4) сняты
 *   4  PERIPH    тактирование SPI1, SPI2, TIM16, ADC12 снято
 *   5  PVD       PVD выключен
 *   6  VDDA      питание аналоговой части (VDDA) выключено (HAL_PWREx_DisableVddA)
 *   7  PINS      неиспользуемые выводы в analog: K2..K4, зуммер, SWD (отладчик отключить!)
 *   8  LPTIM     LPTIM1 (таймбейз HAL) и LSI выключены; дальше HAL_GetTick() стоит
 *   9  STOP3     вместо Stop 2 - Stop 3 (будит тоже K1; память и регистры сохраняются)
 *   10 RAM OFF   Stop 3 без удержания SRAM/кэша (содержимое теряется); после K1 - сброс МК и тест начнётся заново
 *   11 SHUTDOWN  режим Shutdown, пробуждение WKUP1 (PA0 = K1), выводы удерживаются PWR-подтяжками вниз;
 *                после K1 - сброс МК (как при включении питания), тест начнётся заново
 *
 * Если после шага N ток не упал, этот шаг ничего не даёт. Если после шага 7 (всё, что можно выключить в
 * Stop 2) ток всё ещё около 0.43 мА, дело не в МК: остаются плата, ORing, TPS63802, SD-модуль и т. п.
 * Шаги 10 и 11 заканчиваются сбросом МК, поэтому для повторного замера любого шага собирается тест с
 * -DPURRGO_HWTEST_FLOOR_FIRST=N (шаги до N применяются без ожидания).
 *
 * Как понять, на каком шаге тест: в начале шага светодиод PC13 мигает N раз (N - номер шага), затем МК спит.
 * Строки HWTEST в UART идут только до шага 2 (дальше USART1 выключен): в начале печатается вся таблица шагов.
 * Перед замером отключите отладчик и USB-UART (на старте есть пауза PURRGO_HWTEST_FLOOR_START_S, светодиод
 * мигает часто). K1 на HAT; если HAT отсоединён, замыкайте PA0 на GND.
 *
 * Параметры (-D или CMake, пустое значение - умолчание):
 *   PURRGO_HWTEST_FLOOR_FIRST    первый шаг с ожиданием (по умолчанию 1)
 *   PURRGO_HWTEST_FLOOR_LAST     последний шаг (по умолчанию 11)
 *   PURRGO_HWTEST_FLOOR_START_S  пауза перед первым шагом, с (по умолчанию 10)
 *   PURRGO_HWTEST_FLOOR_RELEASE  маска групп выводов, которые на шаге 7 (PINS) тоже уходят в analog (Hi-Z), по
 *                                умолчанию 0. Нужна, когда ток не зависит от состояния МК (одинаков вплоть до
 *                                Shutdown): тогда нагрузку создаёт уровень, который МК держит на каком-то выводе
 *                                (подтяжка на плате, светодиод, вход соседней микросхемы). Биты:
 *                                1 - SD (SD_PWR, SD_CS, SPI2 SCK/MISO/MOSI), 2 - GNSS_EN, 4 - HAT (RST, CS, DC,
 *                                SCK, MOSI, BUSY), 8 - Alive_LED (PC13), 16 - PWR_SRC (PA8).
 *                                Порядок: собрать с 31 (всё отпущено), замерить на шаге 7; если ток упал
 *                                до ~0.3 мА - делить маску пополам, пока не останется одна группа.
 */

#include "hw_test.h"

#if defined(PURRGO_HW_TEST_ENABLED) && defined(PURRGO_HW_TEST_STOP_FLOOR)

#include "main.h"
#include "usart.h"
#include "hat_power.h"
#include "sd_card.h"
#include "sound_stm32.h"
#include "stop_mode.h"
#include "supply_stm32.h"
#include "purrgo/logger.h"

#include <stdbool.h>
#include <stdint.h>

#ifndef PURRGO_HWTEST_FLOOR_FIRST
#define PURRGO_HWTEST_FLOOR_FIRST 1U
#endif
#ifndef PURRGO_HWTEST_FLOOR_LAST
#define PURRGO_HWTEST_FLOOR_LAST 11U
#endif
#ifndef PURRGO_HWTEST_FLOOR_START_S
#define PURRGO_HWTEST_FLOOR_START_S 10U
#endif
#ifndef PURRGO_HWTEST_FLOOR_RELEASE
#define PURRGO_HWTEST_FLOOR_RELEASE 0U
#endif

#define HT(...) purrgo_logger_write(__VA_ARGS__)

_Static_assert(K1_Pin == GPIO_PIN_0, "STOP_FLOOR: K1 must be on EXTI line 0 (PA0, WKUP1)");

enum
{
    STEP_BASE = 1,
    STEP_USART1,
    STEP_GNSS,
    STEP_PERIPH,
    STEP_PVD,
    STEP_VDDA,
    STEP_PINS,
    STEP_LPTIM,
    STEP_STOP3,
    STEP_RAM_OFF,
    STEP_SHUTDOWN,
    STEP_COUNT = STEP_SHUTDOWN
};

static const char *const k_step_names[STEP_COUNT + 1] =
{
    [STEP_BASE]     = "BASE      Stop 2 as in POWER OFF",
    [STEP_USART1]   = "USART1    off (clock, PA9/PA10 analog)",
    [STEP_GNSS]     = "GNSS      LPDMA1/LPUART1 clocks off, SRDAMR LPUART1/LPDMA1/SRAM4 cleared",
    [STEP_PERIPH]   = "PERIPH    SPI1/SPI2/TIM16/ADC12 clocks off",
    [STEP_PVD]      = "PVD       off",
    [STEP_VDDA]     = "VDDA      off (HAL_PWREx_DisableVddA)",
    [STEP_PINS]     = "PINS      K2..K4, buzzer, SWD -> analog (+ groups of PURRGO_HWTEST_FLOOR_RELEASE)",
    [STEP_LPTIM]    = "LPTIM     LPTIM1 and LSI off (HAL tick stops)",
    [STEP_STOP3]    = "STOP3     Stop 3 instead of Stop 2",
    [STEP_RAM_OFF]  = "RAM OFF   Stop 3, SRAM/cache retention off, reset on wake",
    [STEP_SHUTDOWN] = "SHUTDOWN  WKUP1=K1, PWR pull-downs, reset on wake",
};

/* ------------------------------ вспомогательное ----------------------------- */

/* Грубая задержка без таймеров (HAL_GetTick() с шага 8 стоит); точность не нужна, только вспышки светодиода. */
static void spin_ms(uint32_t ms)
{
    volatile uint32_t n = (SystemCoreClock / 6000U) * ms;

    while (n != 0U)
    {
        n--;
    }
}

static void led(bool on)
{
    HAL_GPIO_WritePin(Alive_LED_GPIO_Port, Alive_LED_Pin, on ? GPIO_PIN_RESET : GPIO_PIN_SET);   /* включается низким */
}

static void blink(uint32_t count)
{
    for (uint32_t i = 0U; i < count; i++)
    {
        led(true);
        spin_ms(120U);
        led(false);
        spin_ms(220U);
    }
    spin_ms(400U);
}

static void pin_analog(GPIO_TypeDef *port, uint32_t pin)
{
    GPIO_InitTypeDef g = {0};

    g.Pin = pin;
    g.Mode = GPIO_MODE_ANALOG;
    g.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(port, &g);
}

/* ---------------------------- состояние как при POWER OFF ------------------- */

static void apply_base(void)
{
    purrgo_sd_park();                                           /* карта обесточена, линии запаркованы */
    purrgo_supply_stm32_init();                                 /* PVD включён */
    purrgo_sound_stm32_init();                                  /* зуммер в Low */
    (void)purrgo_stop2_init();                                  /* SRDAMR, HSI16 после Stop */
    HAL_GPIO_WritePin(GNSS_EN_GPIO_Port, GNSS_EN_Pin, GPIO_PIN_RESET);   /* GNSS выключен по EN */
    (void)HAL_UART_DeInit(&hlpuart1);                           /* PA2/PA3 в analog, как в purrgo_gnss_power_off() */
    purrgo_hat_sleep_lines();                                   /* HAT спит: RST = 0, линии в 0, BUSY analog */
}

static void apply_step(uint32_t step)
{
    switch (step)
    {
    case STEP_BASE:
        apply_base();
        break;

    case STEP_USART1:
        (void)HAL_UART_DeInit(&huart1);
        break;

    case STEP_GNSS:
        CLEAR_BIT(RCC->SRDAMR, RCC_SRDAMR_LPUART1AMEN | RCC_SRDAMR_LPDMA1AMEN | RCC_SRDAMR_SRAM4AMEN);
        __HAL_RCC_LPDMA1_CLK_DISABLE();
        __HAL_RCC_LPUART1_CLK_DISABLE();
        break;

    case STEP_PERIPH:
        __HAL_RCC_SPI1_CLK_DISABLE();
        __HAL_RCC_SPI2_CLK_DISABLE();
        __HAL_RCC_TIM16_CLK_DISABLE();
        __HAL_RCC_ADC12_CLK_DISABLE();
        break;

    case STEP_PVD:
        HAL_PWR_DisablePVD();
        break;

    case STEP_VDDA:
        HAL_PWREx_DisableVddA();
        break;

    case STEP_PINS:
        pin_analog(K2_GPIO_Port, K2_Pin);
        pin_analog(K3_GPIO_Port, K3_Pin);
        pin_analog(K4_GPIO_Port, K4_Pin);
        pin_analog(BUZZER_P_GPIO_Port, BUZZER_P_Pin);
        pin_analog(BUZZER_N_GPIO_Port, BUZZER_N_Pin);
        pin_analog(GPIOA, GPIO_PIN_13 | GPIO_PIN_14);           /* SWD: отладчик до сброса недоступен */

        /* Поиск внешней нагрузки: выводы, которые МК держит в заданном уровне, отпускаются в Hi-Z. */
        if ((PURRGO_HWTEST_FLOOR_RELEASE & 1U) != 0U)
        {
            pin_analog(SD_PWR_GPIO_Port, SD_PWR_Pin);
            pin_analog(SD_CS_GPIO_Port, SD_CS_Pin);
            pin_analog(GPIOB, GPIO_PIN_13 | GPIO_PIN_14 | GPIO_PIN_15);   /* SPI2 SCK, MISO, MOSI */
        }
        if ((PURRGO_HWTEST_FLOOR_RELEASE & 2U) != 0U)
        {
            pin_analog(GNSS_EN_GPIO_Port, GNSS_EN_Pin);
        }
        if ((PURRGO_HWTEST_FLOOR_RELEASE & 4U) != 0U)
        {
            pin_analog(EINK_RST_GPIO_Port, EINK_RST_Pin);
            pin_analog(EINK_CS_GPIO_Port, EINK_CS_Pin);
            pin_analog(EINK_DC_GPIO_Port, EINK_DC_Pin);
            pin_analog(GPIOA, GPIO_PIN_5 | GPIO_PIN_7);          /* SPI1 SCK, MOSI */
            pin_analog(EINK_BUSY_GPIO_Port, EINK_BUSY_Pin);
        }
        if ((PURRGO_HWTEST_FLOOR_RELEASE & 8U) != 0U)
        {
            pin_analog(Alive_LED_GPIO_Port, Alive_LED_Pin);
        }
        if ((PURRGO_HWTEST_FLOOR_RELEASE & 16U) != 0U)
        {
            pin_analog(PWR_SRC_GPIO_Port, PWR_SRC_Pin);
        }
        break;

    case STEP_LPTIM:
        LPTIM1->CR = 0U;
        __HAL_RCC_LPTIM1_CLK_DISABLE();
        CLEAR_BIT(RCC->SRDAMR, RCC_SRDAMR_LPTIM1AMEN);
        HAL_PWR_EnableBkUpAccess();
        CLEAR_BIT(RCC->BDCR, RCC_BDCR_LSION);                   /* LSION лежит в RCC_BDCR */
        break;

    default:    /* STOP3, RAM_OFF, SHUTDOWN: режим сна выбирается в hold() */
        break;
    }
}

/* ------------------------------------ сон ----------------------------------- */

/*
 * Подготовка к сну (как в purrgo_stop2_power_off()): прерывания выключены, в NVIC остаётся только EXTI0, будит
 * спад на K1. Если K1 уже нажата, ждём отпускания: спад до настройки EXTI не разбудил бы.
 */
static void prepare_k1_wake(void)
{
    GPIO_InitTypeDef g = {0};

    __disable_irq();
    SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk | SCB_ICSR_PENDSVCLR_Msk;

    for (uint32_t i = 0U; i < (sizeof(NVIC->ICER) / sizeof(NVIC->ICER[0])); i++)
    {
        NVIC->ICER[i] = 0xFFFFFFFFU;
        NVIC->ICPR[i] = 0xFFFFFFFFU;
    }

    for (;;)
    {
        g.Pin = K1_Pin;
        g.Mode = GPIO_MODE_IT_FALLING;
        g.Pull = GPIO_PULLUP;
        g.Speed = GPIO_SPEED_FREQ_LOW;
        HAL_GPIO_Init(K1_GPIO_Port, &g);
        __HAL_GPIO_EXTI_CLEAR_FALLING_IT(K1_Pin);
        NVIC_ClearPendingIRQ(EXTI0_IRQn);
        NVIC_EnableIRQ(EXTI0_IRQn);

        if (HAL_GPIO_ReadPin(K1_GPIO_Port, K1_Pin) != GPIO_PIN_RESET)
        {
            break;
        }
        spin_ms(50U);
    }
}

/* Stop 2 или Stop 3 до нажатия K1, затем возврат (память и регистры сохранены). */
static void hold_stop(uint32_t lpms)
{
    do
    {
        prepare_k1_wake();
        MODIFY_REG(PWR->CR1, PWR_CR1_LPMS, lpms);
        SET_BIT(SCB->SCR, SCB_SCR_SLEEPDEEP_Msk);
        __DSB();
        __WFI();
        CLEAR_BIT(SCB->SCR, SCB_SCR_SLEEPDEEP_Msk);
    } while (__HAL_GPIO_EXTI_GET_FALLING_IT(K1_Pin) == 0U);    /* ложное пробуждение - снова спать */

    __HAL_GPIO_EXTI_CLEAR_FALLING_IT(K1_Pin);
    NVIC_ClearPendingIRQ(EXTI0_IRQn);
    SystemCoreClockUpdate();                                    /* после Stop системная частота - HSI16 */

    while (HAL_GPIO_ReadPin(K1_GPIO_Port, K1_Pin) == GPIO_PIN_RESET)
    {
    }
    spin_ms(60U);                                               /* дребезг отпускания */
}

/*
 * Stop 3 без удержания SRAM и кэша. После пробуждения содержимое SRAM потеряно, в том числе стек: возвращаться
 * из функции нельзя, сразу сброс МК. Функция не использует стек после WFI.
 */
static void __attribute__((noreturn, noinline)) hold_stop3_ram_off(void)
{
    prepare_k1_wake();

    CLEAR_BIT(ICACHE->CR, ICACHE_CR_EN);                        /* память кэша потеряется: до сна выключить сам кэш */

    HAL_PWREx_DisableRAMsContentStopRetention(PWR_SRAM1_FULL_STOP);
    HAL_PWREx_DisableRAMsContentStopRetention(PWR_SRAM2_FULL_STOP);
#ifdef PWR_SRAM3_FULL_STOP
    HAL_PWREx_DisableRAMsContentStopRetention(PWR_SRAM3_FULL_STOP);
#endif
    HAL_PWREx_DisableRAMsContentStopRetention(PWR_SRAM4_FULL_STOP);
    HAL_PWREx_DisableRAMsContentStopRetention(PWR_ICACHE_FULL_STOP);
#ifdef PWR_DCACHE1_FULL_STOP
    HAL_PWREx_DisableRAMsContentStopRetention(PWR_DCACHE1_FULL_STOP);
#endif
#ifdef PWR_PKA32RAM_FULL_STOP
    HAL_PWREx_DisableRAMsContentStopRetention(PWR_PKA32RAM_FULL_STOP);
#endif
#ifdef PWR_PERIPHRAM_FULL_STOP
    HAL_PWREx_DisableRAMsContentStopRetention(PWR_PERIPHRAM_FULL_STOP);
#endif

    MODIFY_REG(PWR->CR1, PWR_CR1_LPMS, PWR_CR1_LPMS_0 | PWR_CR1_LPMS_1);   /* Stop 3 */
    SET_BIT(SCB->SCR, SCB_SCR_SLEEPDEEP_Msk);
    __DSB();
    __asm volatile("wfi");

    for (;;)                                                    /* любое пробуждение - сброс */
    {
        SCB->AIRCR = (0x5FAUL << SCB_AIRCR_VECTKEY_Pos) | (SCB->AIRCR & SCB_AIRCR_PRIGROUP_Msk) |
                     SCB_AIRCR_SYSRESETREQ_Msk;
        __DSB();
    }
}

static void pd(GPIO_TypeDef *port, uint32_t pin)
{
    const uint32_t pwr_port = (port == GPIOA) ? PWR_GPIO_A : (port == GPIOB) ? PWR_GPIO_B : PWR_GPIO_C;

    (void)HAL_PWREx_EnableGPIOPullDown(pwr_port, pin);          /* бит PWR_PDCRx совпадает с маской GPIO_PIN_x */
}

/*
 * Shutdown: питание ядра, SRAM и периферии снято, выводы без PWR-подтяжек уходят в Hi-Z. Hi-Z нельзя оставлять
 * там, где вход на другой стороне включает нагрузку: GNSS_EN (модуль включится), SD_PWR (включится ключ карты),
 * линии HAT (RST/CS/DC/SCK/MOSI подпитали бы его через защитные диоды). Эти выводы - вниз. Будит WKUP1 = PA0 (K1)
 * по спаду, подтяжка K1 вверх - тоже в PWR.
 */
static void __attribute__((noreturn)) hold_shutdown(void)
{
    prepare_k1_wake();

    HAL_PWREx_EnablePullUpPullDownConfig();
    pd(SD_PWR_GPIO_Port, SD_PWR_Pin);
    pd(GNSS_EN_GPIO_Port, GNSS_EN_Pin);
    pd(EINK_RST_GPIO_Port, EINK_RST_Pin);
    pd(EINK_CS_GPIO_Port, EINK_CS_Pin);
    pd(EINK_DC_GPIO_Port, EINK_DC_Pin);
    pd(GPIOA, GPIO_PIN_5 | GPIO_PIN_7);                         /* SPI1 SCK, MOSI (HAT) */
    pd(GPIOB, GPIO_PIN_13 | GPIO_PIN_15);                       /* SPI2 SCK, MOSI (SD) */
    pd(GPIOB, GPIO_PIN_12);                                     /* SD_CS */
    (void)HAL_PWREx_EnableGPIOPullUp(PWR_GPIO_A, PWR_GPIO_BIT_0);   /* K1 */

    WRITE_REG(PWR->WUSCR, PWR_WUSCR_CWUF);                      /* сбросить флаги пробуждения */
    HAL_PWR_EnableWakeUpPin(PWR_WAKEUP_PIN1_LOW_0);             /* WKUP1 = PA0, спад */
    HAL_PWREx_EnterSHUTDOWNMode();

    for (;;)                                                    /* не достигается: из Shutdown выход только сбросом */
    {
        SCB->AIRCR = (0x5FAUL << SCB_AIRCR_VECTKEY_Pos) | (SCB->AIRCR & SCB_AIRCR_PRIGROUP_Msk) |
                     SCB_AIRCR_SYSRESETREQ_Msk;
        __DSB();
    }
}

static void hold(uint32_t step)
{
    if (step <= STEP_LPTIM)
    {
        hold_stop(PWR_CR1_LPMS_1);                              /* Stop 2 */
    }
    else if (step == STEP_STOP3)
    {
        hold_stop(PWR_CR1_LPMS_0 | PWR_CR1_LPMS_1);             /* Stop 3 */
    }
    else if (step == STEP_RAM_OFF)
    {
        hold_stop3_ram_off();
    }
    else
    {
        hold_shutdown();
    }
}

/* ------------------------------------- тест --------------------------------- */

void purrgo_hw_test_stop_floor(void)
{
    uint32_t first = PURRGO_HWTEST_FLOOR_FIRST;
    uint32_t last = PURRGO_HWTEST_FLOOR_LAST;

    if (first < 1U)
    {
        first = 1U;
    }
    if (last > (uint32_t)STEP_COUNT)
    {
        last = STEP_COUNT;
    }

    HT("HWTEST STOP_FLOOR start: steps %lu..%lu, K1 = next step, LED blinks = step number\r\n",
       (unsigned long)first, (unsigned long)last);
    for (uint32_t s = 1U; s <= (uint32_t)STEP_COUNT; s++)
    {
        HT("HWTEST STOP_FLOOR   %2lu  %s\r\n", (unsigned long)s, k_step_names[s]);
    }
    HT("HWTEST STOP_FLOOR: disconnect the debugger and USB-UART within %lu s, then measure\r\n",
       (unsigned long)PURRGO_HWTEST_FLOOR_START_S);

    for (uint32_t i = 0U; i < (PURRGO_HWTEST_FLOOR_START_S * 4U); i++)
    {
        led((i & 1U) == 0U);
        HAL_Delay(125U);
    }
    led(false);

    for (uint32_t step = 1U; step <= last; step++)
    {
        apply_step(step);
        if (step < first)
        {
            continue;
        }
        blink(step);
        hold(step);
    }

    /* Все шаги пройдены: перезапуск теста. */
    __disable_irq();
    SCB->AIRCR = (0x5FAUL << SCB_AIRCR_VECTKEY_Pos) | (SCB->AIRCR & SCB_AIRCR_PRIGROUP_Msk) |
                 SCB_AIRCR_SYSRESETREQ_Msk;
    __DSB();
    for (;;)
    {
    }
}

#endif /* PURRGO_HW_TEST_ENABLED && PURRGO_HW_TEST_STOP_FLOOR */
