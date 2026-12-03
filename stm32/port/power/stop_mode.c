/*
 * Stop 2 (читалка, карта, путевой компьютер, трекер). См. stop_mode.h.
 *
 * Будильник и время HAL даёт LPTIM1 (timebase.c): он тактируется от LSI, идёт и в
 * Stop 2, поэтому после сна HAL_GetTick() уже верный, добирать время не нужно.
 */
#include "stop_mode.h"
#include "watchdog.h"

#include "main.h"
#include "usart.h"
#include "buttons.h"
#include "timebase.h"
#include "gnss_stop.h"
#include "eink_wake.h"
#include "purrgo/logger.h"
#include "purrgo/hw_fault.h"

#include <stdbool.h>
#include <stdint.h>

/* Определена в main.c (CubeMX). После Stop 2 PLL выключен: поднимаем заново. */
extern void SystemClock_Config(void);

/*
 * 1 - оставить отладку включённой в Stop (DBG_STOP): отладчик не отваливается,
 * но ток в Stop 2 больше. Для замеров тока - 0 и питание без отладчика.
 */
#ifndef PURRGO_STOP_KEEP_DEBUG
#define PURRGO_STOP_KEEP_DEBUG 0
#endif

/*
 * 1 - держать HSI16 включённым и в Stop (RCC_CR.HSIKERON). По умолчанию 0: ядро LPUART1 запрашивает
 * HSI16 само по старт-биту (автономный режим). Включать только если на железе в Stop 2 терялись байты
 * (в логе «GNSS RX error» сразу после пробуждения от приёма).
 */
#ifndef PURRGO_STOP_HSI_KERNEL_ON
#define PURRGO_STOP_HSI_KERNEL_ON 0
#endif

/*
 * 1 - диагностика Stop 2 (только в сборке с уровнем DEBUG): после каждого пробуждения (первые
 * STOP_DIAG_FIRST, затем каждое STOP_DIAG_EVERY-е) строка "Stop2 wake #N": сколько тиков HAL прошло за сон
 * при заказанном будильнике, сработал ли будильник LPTIM1 (CC1IF), флаги LPUART1 и кнопки. Если тики во
 * сне не идут (slept = 0 при будильнике в секунды), а timer всегда 0 - LPTIM1 во сне не тактируется.
 * Строки пишутся блокирующим UART: включать только для разбора, на ток и тайминги это влияет.
 */
#ifndef PURRGO_STOP_DIAG
#define PURRGO_STOP_DIAG 0
#endif
#if (PURRGO_STOP_DIAG != 0) && (PURRGO_LOG_LEVEL >= PURRGO_LOG_LEVEL_DEBUG)
#define STOP_DIAG_ACTIVE 1
#else
#define STOP_DIAG_ACTIVE 0
#endif
#define STOP_DIAG_FIRST 40U
#define STOP_DIAG_EVERY 100U

typedef struct
{
    GPIO_TypeDef *port;
    uint16_t      pin;
} wake_pin_t;

/* Кнопки берутся из CubeMX-меток K1..K4 (main.h), как и в buttons.c. */
static const wake_pin_t k_wake_pins[] =
{
    { K1_GPIO_Port, K1_Pin },
    { K2_GPIO_Port, K2_Pin },
    { K3_GPIO_Port, K3_Pin },
    { K4_GPIO_Port, K4_Pin },
};
#define WAKE_PIN_COUNT (sizeof(k_wake_pins) / sizeof(k_wake_pins[0]))

static bool s_ready;
static bool s_logged_first;
#if STOP_DIAG_ACTIVE
static uint32_t s_diag_wakes;
#endif

static IRQn_Type exti_irqn(uint16_t pin)
{
    /* EXTI0..EXTI15_IRQn идут подряд. */
    return (IRQn_Type)((int)EXTI0_IRQn + (int)__builtin_ctz((unsigned)pin));
}

bool purrgo_stop2_init(void)
{
    /* Будильник и время HAL - LPTIM1 (HAL_InitTick() в timebase.c). */
    if (!purrgo_timebase_ready())
    {
        purrgo_hw_fault(PURRGO_HWF_SYSTEM, "LPTIM1 timebase is not running (Stop 2 unavailable)");
        return false;
    }

    __HAL_RCC_PWR_CLK_ENABLE();

    /* После Stop 2 системная частота - HSI16 (ниже поднимается PLL). */
    __HAL_RCC_WAKEUPSTOP_CLK_CONFIG(RCC_STOP_WAKEUPCLOCK_HSI);

    /*
     * Приём GNSS в Stop 2 идёт без ядра: LPUART1 (ядро HSI16), LPDMA1 и SRAM4 (буфер приёма) должны
     * оставаться тактированными в Stop 0/1/2 (автономный режим домена SRD, RM0456, RCC_SRDAMR).
     * Если GNSS выключен (читалка), LPUART1 остановлен и на ток эти биты не влияют.
     */
    SET_BIT(RCC->SRDAMR, RCC_SRDAMR_LPUART1AMEN | RCC_SRDAMR_LPDMA1AMEN | RCC_SRDAMR_SRAM4AMEN);

    /*
     * LPTIM1 (таймбейз HAL и будильник Stop 2, timebase.c) тоже в домене SRD: без LPTIM1AMEN его шина и
     * ядро в Stop 2 не тактируются, счёт HAL_GetTick() во сне стоит, а будильник не срабатывает (в
     * RCC_APB3SMENR есть только Sleep и Stop 0/1). Тогда МК в Stop 2 будят лишь кнопки и байты GNSS, а время в
     * логе и таймауты ядра отстают от реального.
     */
    SET_BIT(RCC->SRDAMR, RCC_SRDAMR_LPTIM1AMEN);

#if (PURRGO_STOP_HSI_KERNEL_ON != 0)
    /* HSI16 не гаснет в Stop (ток больше): запасной вариант, если LPUART1 теряет первый байт пачки. */
    SET_BIT(RCC->CR, RCC_CR_HSIKERON);
#endif

#if (PURRGO_STOP_KEEP_DEBUG != 0)
    HAL_DBGMCU_EnableDBGStopMode();
#endif

    s_ready = true;
    PURRGO_LOG("Stop2: ready (wake timer: LPTIM1 on LSI)\r\n");
    return true;
}

/*
 * Кнопки -> EXTI только по спаду (будит нажатие, а не отпускание). false -
 * какая-то кнопка уже нажата. Линии EXTI и векторы NVIC кнопок включены всегда
 * (CubeMX, оба фронта, см. buttons.c); здесь режим на время сна сужается до
 * спада.
 */
static bool arm_buttons(void)
{
    GPIO_InitTypeDef gpio = {0};

    for (unsigned i = 0U; i < WAKE_PIN_COUNT; i++)
    {
        gpio.Pin = k_wake_pins[i].pin;
        gpio.Mode = GPIO_MODE_IT_FALLING;
        gpio.Pull = GPIO_PULLUP;
        gpio.Speed = GPIO_SPEED_FREQ_LOW;
        HAL_GPIO_Init(k_wake_pins[i].port, &gpio);

        __HAL_GPIO_EXTI_CLEAR_RISING_IT(k_wake_pins[i].pin);
        __HAL_GPIO_EXTI_CLEAR_FALLING_IT(k_wake_pins[i].pin);
        NVIC_ClearPendingIRQ(exti_irqn(k_wake_pins[i].pin));
    }

    /*
     * Фронт, случившийся до настройки EXTI, не разбудит: проверяем уровень уже
     * после включения EXTI. Прерывания выключены (PRIMASK), гонки нет.
     */
    for (unsigned i = 0U; i < WAKE_PIN_COUNT; i++)
    {
        if (HAL_GPIO_ReadPin(k_wake_pins[i].port, k_wake_pins[i].pin) == GPIO_PIN_RESET)
        {
            return false;
        }
    }
    return true;
}

/*
 * Вернуть кнопкам обычный режим EXTI (оба фронта, векторы NVIC остаются
 * включёнными: их обслуживает buttons.c). Фронт, разбудивший МК, здесь
 * сбрасывается вместе с ожидающим прерыванием (PRIMASK ещё взведён), поэтому
 * драйверу кнопок явно заказывается опрос: он увидит уровень нажатой кнопки и
 * пройдёт debounce.
 */
static void disarm_buttons(void)
{
    GPIO_InitTypeDef gpio = {0};

    for (unsigned i = 0U; i < WAKE_PIN_COUNT; i++)
    {
        gpio.Pin = k_wake_pins[i].pin;
        gpio.Mode = GPIO_MODE_IT_RISING_FALLING;
        gpio.Pull = GPIO_PULLUP;
        gpio.Speed = GPIO_SPEED_FREQ_LOW;
        HAL_GPIO_Init(k_wake_pins[i].port, &gpio);   /* перенастраивает и линию EXTI */

        __HAL_GPIO_EXTI_CLEAR_RISING_IT(k_wake_pins[i].pin);
        __HAL_GPIO_EXTI_CLEAR_FALLING_IT(k_wake_pins[i].pin);
        NVIC_ClearPendingIRQ(exti_irqn(k_wake_pins[i].pin));
    }

    purrgo_stm32_buttons_request_poll();
}

bool purrgo_stop2_enter(uint32_t max_ms, bool wake_on_busy)
{
    if (!s_ready)
    {
        return false;
    }

    if (!s_logged_first)
    {
        s_logged_first = true;
        PURRGO_LOG("Stop2: first entry, wake period <= %lu ms\r\n", (unsigned long)max_ms);
    }

    __disable_irq();

    /*
     * Источники пробуждения: кнопки (спад), приём GNSS (первый байт, если GNSS включён), спад BUSY
     * E-Ink (если задание ждёт панель) и будильник LPTIM1. Любой отказ (в том числе BUSY уже низкий) -
     * в Stop не входим, вызывающий уходит в обычный Sleep.
     */
    if (!arm_buttons() || !purrgo_gnss_stop_arm() ||
        (wake_on_busy && !purrgo_eink_busy_wake_arm()) ||
        !purrgo_timebase_wake_arm(max_ms))
    {
        if (wake_on_busy)
        {
            purrgo_eink_busy_wake_disarm();
        }
        purrgo_gnss_stop_disarm();
        purrgo_timebase_wake_disarm();
        disarm_buttons();
        __enable_irq();
        return false;
    }

#if STOP_DIAG_ACTIVE
    const uint32_t diag_tick0 = HAL_GetTick();
#endif

    HAL_PWREx_EnterSTOP2Mode(PWR_STOPENTRY_WFI);

    /* ---- проснулись; PRIMASK всё ещё взведён ---- */

#if STOP_DIAG_ACTIVE
    /* Причина пробуждения: снимок до disarm (он сбрасывает флаги). */
    const uint32_t diag_lptim_isr = LPTIM1->ISR;
    const uint32_t diag_lpuart_isr = LPUART1->ISR;
    uint32_t diag_btn = 0U;
    for (unsigned i = 0U; i < WAKE_PIN_COUNT; i++)
    {
        if (__HAL_GPIO_EXTI_GET_FALLING_IT(k_wake_pins[i].pin) != 0U)
        {
            diag_btn |= (1UL << i);
        }
    }
#endif

    /* Снять NVIC-линии, пока прерывания выключены: настоящих обработчиков у них нет. */
    if (wake_on_busy)
    {
        purrgo_eink_busy_wake_disarm();
    }
    purrgo_gnss_stop_disarm();
    purrgo_timebase_wake_disarm();
    disarm_buttons();
    __enable_irq();

    /*
     * Время HAL (LPTIM1 на LSI) шло и во сне, добирать его не нужно. Стартовая
     * частота после Stop 2 - HSI16; PLL поднимается заново, HAL_RCC_* ждёт по
     * HAL_GetTick(), а HAL_InitTick() в конце повторный вызов без последствий.
     */
    SystemClock_Config();

#if STOP_DIAG_ACTIVE
    s_diag_wakes++;
    if ((s_diag_wakes <= STOP_DIAG_FIRST) || ((s_diag_wakes % STOP_DIAG_EVERY) == 0U))
    {
        PURRGO_LOGD("Stop2 wake #%lu: slept %lu ms (alarm %lu ms), timer=%u lpuart_isr=0x%lX btn=0x%lX\r\n",
                    (unsigned long)s_diag_wakes, (unsigned long)(HAL_GetTick() - diag_tick0),
                    (unsigned long)max_ms, (unsigned)(((diag_lptim_isr & LPTIM_ISR_CC1IF) != 0U) ? 1U : 0U),
                    (unsigned long)diag_lpuart_isr, (unsigned long)diag_btn);
    }
#endif

    return true;
}

/*
 * Сторожевой таймер (watchdog.h) считает и в Stop 2. Обычный сон ограничен PURRGO_STOP2_MAX_MS (5 с), а в
 * выключенном состоянии и при останове будить некому, поэтому цикл просыпается раз в это время, сбрасывает
 * IWDG и засыпает снова. Должно быть заметно меньше PURRGO_WDG_TIMEOUT_MS. Расход: пробуждение раз в 10 с
 * на десятки микросекунд, на фоне тока выключенного прибора незаметно.
 */
#ifndef PURRGO_WDG_STOP_KICK_MS
#define PURRGO_WDG_STOP_KICK_MS 10000U
#endif

#if PURRGO_WATCHDOG
_Static_assert((2U * PURRGO_WDG_STOP_KICK_MS) < PURRGO_WDG_TIMEOUT_MS,
               "PURRGO_WDG_STOP_KICK_MS must be less than half of PURRGO_WDG_TIMEOUT_MS");
#endif

/* Будильник на период сброса IWDG; без IWDG не нужен. */
static void wdg_wake_arm(void)
{
#if PURRGO_WATCHDOG
    (void)purrgo_timebase_wake_arm(PURRGO_WDG_STOP_KICK_MS);
#endif
}

static void wdg_wake_done(void)
{
#if PURRGO_WATCHDOG
    purrgo_timebase_wake_disarm();
#endif
    purrgo_wdg_kick();
}

/*
 * Последние штрихи перед сном, из которого выход только сбросом (POWER OFF и останов после аварийных
 * перезапусков). Вызывать после последнего PURRGO_LOG: логгер переключает Alive_LED после каждого сообщения,
 * так что без явного выключения светодиод (около 1 мА через 1.5 кОм) оставался бы включённым при нечётном
 * числе сообщений.
 *   - Alive_LED (PC13) гасится (включается низким уровнем);
 *   - USART1 (отладочный UART) выключен, PA9/PA10 в Analog: адаптер не подпитывает МК и не нагружает линии;
 *   - автономный режим LPUART1/LPDMA1/SRAM4 снят: GNSS выключен, приёма во сне нет, будить нечем;
 *   - PVD выключен: следить за питанием после выключения не нужно;
 *   - LPTIM1 остаётся в автономном режиме только если нужен будильник сброса IWDG (keep_lptim1).
 */
static void final_power_down(bool keep_lptim1)
{
    HAL_GPIO_WritePin(Alive_LED_GPIO_Port, Alive_LED_Pin, GPIO_PIN_SET);
    (void)HAL_UART_DeInit(&huart1);
    CLEAR_BIT(RCC->SRDAMR, RCC_SRDAMR_LPUART1AMEN | RCC_SRDAMR_LPDMA1AMEN | RCC_SRDAMR_SRAM4AMEN);
    if (!keep_lptim1)
    {
        CLEAR_BIT(RCC->SRDAMR, RCC_SRDAMR_LPTIM1AMEN);
    }
    HAL_PWR_DisablePVD();
}

/*
 * Эксперимент по току POWER OFF (по умолчанию 0 - ничего не меняется). Маска битов, которые
 * purrgo_stop2_power_off() применяет прямо перед уходом в Stop 2 (после final_power_down()), чтобы повторить
 * условия power-bench (все выводы в analog) на штатной прошивке. После пробуждения K1 всё равно идёт сброс МК,
 * поэтому состояние выводов само не восстанавливается и не мешает. Только для замеров тока.
 *
 *     1  SD: PA4 (SD_PWR), PB10, PB12, PB13, PB14, PB15 -> analog
 *     2  GNSS_EN (PB0) -> analog
 *     4  HAT: PB2, PB7, PB8, PB9, PA5, PA7 -> analog
 *     8  Alive_LED (PC13) -> analog
 *    16  PWR_SRC (PA8) -> analog
 *    32  K2, K3, K4 (PA1, PC14, PC15) -> analog (K1 остаётся: она будит МК)
 *    64  зуммер (PA6, PB6) -> analog
 *   128  питание VDDA выключено (HAL_PWREx_DisableVddA)
 *   256  LSI выключен и LPTIM1 без автономного режима (нужна сборка с -DPURRGO_WATCHDOG=0: иначе IWDG
 *        включит LSI сам и сбросит МК через ~25 с)
 *
 * Порядок замеров: 31 (все группы выводов), затем делить пополам, пока не останется одна группа.
 * Если ток не упал даже с 31, дело не в выводах: пробовать 128, 256 и 511 (всё сразу).
 *   cmake --preset stm32u5-release -DCMAKE_C_FLAGS=-DPURRGO_POWEROFF_RELEASE=31
 */
#ifndef PURRGO_POWEROFF_RELEASE
#define PURRGO_POWEROFF_RELEASE 0
#endif

/*
 * Эксперимент по току POWER OFF, часть 2: отпускание ОТДЕЛЬНЫХ выводов (по умолчанию 0 - ничего не меняется).
 * Группы PURRGO_POWEROFF_RELEASE слишком крупные: маска 127 дала 2.84 мА вместо 0.42, то есть какая-то линия
 * в analog ВКЛЮЧАЕТ нагрузку (вероятнее всего SD_PWR - плавающий EN ключа - или RST дисплея), и безопасные линии
 * из той же маски так и не были проверены отдельно. Здесь каждый бит - один вывод. Применяется там же, где
 * PURRGO_POWEROFF_RELEASE (после final_power_down()), вместе с ним или отдельно.
 *
 *  бит  вывод               примечание
 *   0   PA4  SD_PWR         замер: в analog ток не меняется
 *   1   PB13 SD SCK         безопасно (карта обесточена)
 *   2   PB15 SD MOSI        безопасно (карта обесточена)
 *   3   PB0  GNSS_EN        безопасно (GNSS отсоединён)
 *   4   PB9  EINK_RST       замер: в analog ток не меняется
 *   5   PB7  EINK_CS        безопасно, пока RST = Low
 *   6   PB8  EINK_DC        безопасно, пока RST = Low
 *   7   PA5  HAT SCK        безопасно, пока RST = Low
 *   8   PA7  HAT MOSI       безопасно, пока RST = Low
 *   9   PC13 Alive_LED      безопасно (светодиод гаснет и при High, и в analog)
 *  10   PA8  PWR_SRC        в analog при 4.34 В на ST давал +2.4 мА (до exti_disarm()), см. ниже
 *  11   PA1  K2             безопасно
 *  12   PC14 K3             безопасно (на PC14/PC15 ещё кварц Y1, не используется)
 *  13   PC15 K4             безопасно
 *  14   PA6  BUZZER_P       безопасно
 *  15   PB6  BUZZER_N       безопасно
 *
 * Замеры 03.12: PA4 (0x0001) и PB9 (0x0010) в analog тока не меняют (0.42 мА); PA8 (0x0400) даёт +2.4 мА
 * (2.84 мА) при 4.34 В на ST, поэтому 0xFFEE (с PA8) тоже 2.84. Все выводы кроме PA8: 0xFBFF. Только PA8: 0x0400.
 * Линии EXTI у отпускаемых выводов гасятся (exti_disarm()): без этого переход в analog даёт ложный спад.
 *   cmake --preset stm32u5-release -DCMAKE_C_FLAGS=-DPURRGO_POWEROFF_PINS=0x0400
 * Между сборками выключать и включать питание (выключателем батарей), мерить POWER OFF не раньше, чем через
 * ~30 с после входа (ток после выключения HAT и карты оседает).
 */
#ifndef PURRGO_POWEROFF_PINS
#define PURRGO_POWEROFF_PINS 0
#endif

#define POWEROFF_PIN_COUNT 16U
#if (((PURRGO_POWEROFF_PINS) >> POWEROFF_PIN_COUNT) != 0)
#error "PURRGO_POWEROFF_PINS: bits above 15 are not defined"
#endif

#if ((PURRGO_POWEROFF_RELEASE) != 0) || ((PURRGO_POWEROFF_PINS) != 0)
#define PURRGO_POWEROFF_EXPERIMENT 1
#else
#define PURRGO_POWEROFF_EXPERIMENT 0
#endif

#if ((PURRGO_POWEROFF_RELEASE) & 256) && PURRGO_WATCHDOG
#error "PURRGO_POWEROFF_RELEASE bit 256 (LSI off) requires -DPURRGO_WATCHDOG=0"
#endif

#if PURRGO_POWEROFF_EXPERIMENT
/*
 * HAL_GPIO_Init(analog) НЕ выключает линию EXTI вывода: IMR/RTSR/FTSR остаются взведёнными, а переход
 * "вход -> analog" для EXTI выглядит как спад. Поэтому у отпускаемых выводов линию гасим явно (только если
 * она выбрана именно на этот порт: линия 0 принадлежит K1 (PA0), PB0 её трогать не должен).
 */
static void exti_disarm(GPIO_TypeDef *port, uint32_t pins)
{
    for (uint32_t line = 0U; line < 16U; line++)
    {
        if ((pins & (1UL << line)) == 0U)
        {
            continue;
        }
        const uint32_t sel = (EXTI->EXTICR[line >> 2U] >> ((line & 3U) * 8U)) & 0xFFU;
        if (sel == GPIO_GET_INDEX(port))
        {
            EXTI->IMR1  &= ~(1UL << line);
            EXTI->RTSR1 &= ~(1UL << line);
            EXTI->FTSR1 &= ~(1UL << line);
            EXTI->RPR1   =  (1UL << line);   /* сброс флагов записью 1 */
            EXTI->FPR1   =  (1UL << line);
        }
    }
}

static void release_analog(GPIO_TypeDef *port, uint32_t pins)
{
    GPIO_InitTypeDef g = {0};

    exti_disarm(port, pins);

    g.Pin = pins;
    g.Mode = GPIO_MODE_ANALOG;
    g.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(port, &g);
}

static void poweroff_release_experiment(void)
{
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();

#if ((PURRGO_POWEROFF_RELEASE) & 1)
    release_analog(GPIOA, GPIO_PIN_4);
    release_analog(GPIOB, GPIO_PIN_10 | GPIO_PIN_12 | GPIO_PIN_13 | GPIO_PIN_14 | GPIO_PIN_15);
#endif
#if ((PURRGO_POWEROFF_RELEASE) & 2)
    release_analog(GNSS_EN_GPIO_Port, GNSS_EN_Pin);
#endif
#if ((PURRGO_POWEROFF_RELEASE) & 4)
    release_analog(GPIOB, GPIO_PIN_2 | GPIO_PIN_7 | GPIO_PIN_8 | GPIO_PIN_9);
    release_analog(GPIOA, GPIO_PIN_5 | GPIO_PIN_7);
#endif
#if ((PURRGO_POWEROFF_RELEASE) & 8)
    release_analog(Alive_LED_GPIO_Port, Alive_LED_Pin);
#endif
#if ((PURRGO_POWEROFF_RELEASE) & 16)
    release_analog(PWR_SRC_GPIO_Port, PWR_SRC_Pin);
#endif
#if ((PURRGO_POWEROFF_RELEASE) & 32)
    release_analog(K2_GPIO_Port, K2_Pin);
    release_analog(K3_GPIO_Port, K3_Pin);
    release_analog(K4_GPIO_Port, K4_Pin);
#endif
#if ((PURRGO_POWEROFF_RELEASE) & 64)
    release_analog(BUZZER_P_GPIO_Port, BUZZER_P_Pin);
    release_analog(BUZZER_N_GPIO_Port, BUZZER_N_Pin);
#endif
#if ((PURRGO_POWEROFF_RELEASE) & 128)
    HAL_PWREx_DisableVddA();
#endif
#if ((PURRGO_POWEROFF_RELEASE) & 256)
    CLEAR_BIT(RCC->SRDAMR, RCC_SRDAMR_LPTIM1AMEN);
    HAL_PWR_EnableBkUpAccess();
    CLEAR_BIT(RCC->BDCR, RCC_BDCR_LSION);   /* LSION лежит в RCC_BDCR */
#endif

#if ((PURRGO_POWEROFF_PINS) != 0)
    /* Порядок строк = номера битов PURRGO_POWEROFF_PINS (см. выше). */
    static const struct
    {
        GPIO_TypeDef *port;
        uint16_t      pin;
    } k_pins[POWEROFF_PIN_COUNT] =
    {
        { SD_PWR_GPIO_Port,    SD_PWR_Pin    },   /*  0 */
        { GPIOB,               GPIO_PIN_13   },   /*  1 SD SCK */
        { GPIOB,               GPIO_PIN_15   },   /*  2 SD MOSI */
        { GNSS_EN_GPIO_Port,   GNSS_EN_Pin   },   /*  3 */
        { EINK_RST_GPIO_Port,  EINK_RST_Pin  },   /*  4 */
        { EINK_CS_GPIO_Port,   EINK_CS_Pin   },   /*  5 */
        { EINK_DC_GPIO_Port,   EINK_DC_Pin   },   /*  6 */
        { GPIOA,               GPIO_PIN_5    },   /*  7 HAT SCK */
        { GPIOA,               GPIO_PIN_7    },   /*  8 HAT MOSI */
        { Alive_LED_GPIO_Port, Alive_LED_Pin },   /*  9 */
        { PWR_SRC_GPIO_Port,   PWR_SRC_Pin   },   /* 10 */
        { K2_GPIO_Port,        K2_Pin        },   /* 11 */
        { K3_GPIO_Port,        K3_Pin        },   /* 12 */
        { K4_GPIO_Port,        K4_Pin        },   /* 13 */
        { BUZZER_P_GPIO_Port,  BUZZER_P_Pin  },   /* 14 */
        { BUZZER_N_GPIO_Port,  BUZZER_N_Pin  },   /* 15 */
    };

    for (uint32_t i = 0U; i < POWEROFF_PIN_COUNT; i++)
    {
        if ((((uint32_t)(PURRGO_POWEROFF_PINS) >> i) & 1U) != 0U)
        {
            release_analog(k_pins[i].port, k_pins[i].pin);
        }
    }
#endif
}
#endif /* PURRGO_POWEROFF_EXPERIMENT */

void purrgo_stop2_halt(void)
{
    PURRGO_LOG("Stop2: HALT, no wake sources (switch the batteries off and on)\r\n");

    __disable_irq();
    SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk | SCB_ICSR_PENDSVCLR_Msk;
    for (uint32_t i = 0U; i < (sizeof(NVIC->ICER) / sizeof(NVIC->ICER[0])); i++)
    {
        NVIC->ICER[i] = 0xFFFFFFFFU;
        NVIC->ICPR[i] = 0xFFFFFFFFU;
    }

    /*
     * IWDG здесь не запущен (purrgo_wdg_start() в конце purrgo_stm32_init() не достигается), поэтому
     * периодическое пробуждение для его сброса не нужно: будильников нет, спим без пробуждений.
     */
    final_power_down(false);

    for (;;)
    {
        __DSB();
        HAL_PWREx_EnterSTOP2Mode(PWR_STOPENTRY_WFI);
        __ISB();
        /* Любое пробуждение - снова спать: выйти отсюда можно только выключателем батарей. */
    }
}

void purrgo_stop2_power_off(void)
{
    PURRGO_LOG("Stop2: power off, wake by K1 only (then reset)\r\n");

    GPIO_InitTypeDef gpio = {0};
    gpio.Pin = K1_Pin;
    gpio.Mode = GPIO_MODE_IT_FALLING;
    gpio.Pull = GPIO_PULLUP;
    gpio.Speed = GPIO_SPEED_FREQ_LOW;

    __disable_irq();
    SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk | SCB_ICSR_PENDSVCLR_Msk;

    /* Будить должна только K1: снять все линии NVIC (таймер LPTIM1 тоже). */
    for (uint32_t i = 0U; i < (sizeof(NVIC->ICER) / sizeof(NVIC->ICER[0])); i++)
    {
        NVIC->ICER[i] = 0xFFFFFFFFU;
        NVIC->ICPR[i] = 0xFFFFFFFFU;
    }

    final_power_down(true);   /* IWDG уже идёт: будильник LPTIM1 раз в PURRGO_WDG_STOP_KICK_MS нужен */
#if PURRGO_POWEROFF_EXPERIMENT
    poweroff_release_experiment();
#endif

    for (;;)
    {
        HAL_GPIO_Init(K1_GPIO_Port, &gpio);
        __HAL_GPIO_EXTI_CLEAR_FALLING_IT(K1_Pin);
        NVIC_ClearPendingIRQ(exti_irqn(K1_Pin));
        NVIC_EnableIRQ(exti_irqn(K1_Pin));

        /* Спад до настройки EXTI не разбудит: если K1 удерживается, ждём отпускания. */
        if (HAL_GPIO_ReadPin(K1_GPIO_Port, K1_Pin) == GPIO_PIN_RESET)
        {
            for (volatile uint32_t d = 0U; d < 200000U; d++)
            {
            }
            purrgo_wdg_kick();
            continue;
        }

        wdg_wake_arm();
        __DSB();
        HAL_PWREx_EnterSTOP2Mode(PWR_STOPENTRY_WFI);
        __ISB();
        wdg_wake_done();

        /* Разбудил именно спад на K1 - перезапуск (как при включении питания). */
        if (__HAL_GPIO_EXTI_GET_FALLING_IT(K1_Pin) != 0U)
        {
            NVIC_SystemReset();
        }
        /* Иначе пробуждение ложное: снова спать. */
    }
}
