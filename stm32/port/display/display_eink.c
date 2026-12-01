/*
 * display_eink.c - E-Ink Waveshare 2.7" V2 (176 x 264) на библиотеке epd4g.
 *
 * Слой между display_stm32.c (framebuffer, накопление областей) и epd4g:
 * очередь запросов (одно обновление в работе, остальное сливается), выбор
 * полное/частичное обновление, смена режима панели 4 gray <-> 1 bit,
 * сон HAT в простое (hat_power.c), восстановление после ошибки.
 *
 * Сама библиотека epd4g: считает частичные обновления подряд и заменяет очередное
 * частичное полным (EPD4G_PARTIALS_BEFORE_FULL), а также выключает питание панели
 * после EPD4G_AUTO_POWEROFF_MS простоя (внутри epd4g_poll()). Здесь этого нет.
 * Подробности: docs/architecture.md, раздел "E-Ink driver (epd4g)".
 */
#include "display_eink.h"

#include <string.h>

#include "main.h"
#include "spi.h"
#include "epd4g.h"
#include "epd4g_bw.h"
#include "hat_power.h"
#include "purrgo/logger.h"
#include "purrgo/hw_fault.h"

/* ---------------------------- настройки ---------------------------------- */

/*
 * Делитель SPI1 для панели. Ядро SPI1 у U585 - 80 МГц, делитель 2 даёт
 * ~40 МГц: панель при такой скорости искажает данные. /8 = 10 МГц.
 */
#ifndef PURRGO_EINK_SPI_PRESCALER
#define PURRGO_EINK_SPI_PRESCALER SPI_BAUDRATEPRESCALER_8
#endif

/*
 * Частичных обновлений подряд до полного (сброс «шлейфов»): после стольких частичных
 * библиотека epd4g сама выполняет следующий запрос как полное обновление того же кадра.
 * Самотест на железе (сцены S7, S8: 40 частичных подряд, худший случай) следов не показал,
 * лимит 10 взят с запасом. По умолчанию значения библиотеки (EPD4G_PARTIALS_BEFORE_FULL,
 * EPD4G_BW_PARTIALS_BEFORE_FULL); переопределяются -D и применяются в display_eink_init().
 * Режим автоматического полного обновления в 4 gray - EPD4G_AUTO_FULL_MODE (по умолчанию
 * EPD4G_FULL_FAST, задаётся при сборке библиотеки), в 1 bit - всегда EPD4G_BW_NORMAL.
 */
#ifndef PURRGO_EINK_GRAY_PARTIALS_BEFORE_FULL
#define PURRGO_EINK_GRAY_PARTIALS_BEFORE_FULL EPD4G_PARTIALS_BEFORE_FULL
#endif
#ifndef PURRGO_EINK_MONO_PARTIALS_BEFORE_FULL
#define PURRGO_EINK_MONO_PARTIALS_BEFORE_FULL EPD4G_BW_PARTIALS_BEFORE_FULL
#endif

/* Полное обновление: 4 gray (FAST ~3 с, DEEP ~5 с) и 1 bit (NORMAL ~2 с, FAST ~1 с). */
#ifndef PURRGO_EINK_GRAY_FULL_MODE
#define PURRGO_EINK_GRAY_FULL_MODE EPD4G_FULL_FAST
#endif
#ifndef PURRGO_EINK_MONO_FULL_MODE
#define PURRGO_EINK_MONO_FULL_MODE EPD4G_BW_NORMAL
#endif

/*
 * Сколько панель простаивает до сна HAT, мс. Питание аналоговой части библиотека
 * отключает раньше сама (EPD4G_AUTO_POWEROFF_MS = 500 мс), так что ко сну HAT
 * аналог уже выключен.
 */
#ifndef PURRGO_EINK_SLEEP_AFTER_MS
#define PURRGO_EINK_SLEEP_AFTER_MS 1000U
#endif

/*
 * Наименьшая пауза до следующего обновления, при которой сон HAT окупается, мс (display_eink_set_next_update_hint()).
 * Сон: ~0,3 мА вместо ~1,9 мА, но пробуждение стоит init (~50 мс, 4 gray) или restore (~100 мс, 1 bit).
 * Если пауза неизвестна, HAT засыпает.
 */
#ifndef PURRGO_EINK_HAT_SLEEP_MIN_MS
#define PURRGO_EINK_HAT_SLEEP_MIN_MS 1500U
#endif

/* Пауза перед повтором после ошибки и предел блокирующего ожидания, мс. */
#define EINK_RETRY_DELAY_MS 2000U
#define EINK_WAIT_LIMIT_MS  30000U

/* ------------------------------ состояние -------------------------------- */

typedef enum { OP_NONE, OP_INIT, OP_FULL, OP_PARTIAL, OP_POWEROFF, OP_FORCEOFF } eink_op_t;
typedef enum { HW_OFF, HW_GRAY, HW_MONO } eink_hw_t;

static const uint8_t *s_fb;
static uint8_t s_prev[EPD4G_FB_BYTES];   /* что сейчас на панели: нужно 4 gray для diff и 1 bit для restore после сна HAT */

static display_mode_t s_target_mode = DISPLAY_MODE_GRAY4;

/* Запрос. */
static bool    s_req_full;
static bool    s_req_region;
static int16_t s_rx0, s_ry0, s_rx1, s_ry1;

/* Панель. */
static eink_hw_t s_hw = HW_OFF;                /* в каком режиме инициализирована */
static bool      s_ram_lost;                   /* HAT спал: RAM контроллера потеряна, нужен init (4 gray) или restore (1 bit) */
static bool      s_analog_unsure;              /* операция оборвана (epd4g_abort()): библиотека забыла про аналог, а он мог остаться включённым */
static bool      s_pause_known;                /* приложение сообщило, когда ждать следующее обновление */
static uint32_t  s_pause_until;                /* не раньше этого момента (HAL_GetTick()) */
static bool      s_img_valid;                  /* на панели известная картинка режима s_img_mode */
static display_mode_t s_img_mode;

/* Выполняемая операция. */
static eink_op_t     s_op = OP_NONE;
static display_mode_t s_op_mode;
static uint32_t      s_idle_since;
static uint32_t      s_retry_at;
static bool          s_have_retry;

/*
 * Дисплей признан неисправным (hw_health.h): после последней попытки показать причину панель отключается
 * насовсем (до перезапуска прибора), новые обновления не запускаются.
 *   s_disable_pending - отключение заказано; панель отключается, когда последний кадр прошёл и HAT
 *                       заснул, когда последняя попытка не удалась, либо по сроку s_disable_deadline;
 *   s_disable_not_before - раньше этого момента не отключать: главный цикл ещё не успел заказать кадр
 *                       с причиной (заказ идёт после решения о неисправности).
 */
#define EINK_DISABLE_GRACE_MS    500U
#define EINK_DISABLE_DEADLINE_MS 45000U
static bool          s_disabled;
static bool          s_disable_pending;
static uint32_t      s_disable_not_before;
static uint32_t      s_disable_deadline;

/* ------------------------------- helpers --------------------------------- */

static bool time_reached(uint32_t now, uint32_t t)
{
    return (int32_t)(now - t) >= 0;
}

/*
 * Контроль сна HAT. Сон HAT (RST = 0, линии в 0/analog) наступает сам, когда панель простаивает, но увидеть это
 * снаружи нельзя: только по току. Здесь считается, сколько HAT не спал, и в лог (DEBUG) пишется каждая смена
 * состояния. Если HAT не спит, ничего не происходит и запросов нет дольше PURRGO_EINK_SLEEP_AFTER_MS +
 * PURRGO_EINK_HAT_WATCHDOG_MS, это считается сбоем логики: WARN в лог и принудительный сон (poll_core()).
 */
#ifndef PURRGO_EINK_HAT_WATCHDOG_MS
#define PURRGO_EINK_HAT_WATCHDOG_MS 5000U
#endif

static uint32_t s_hat_t0;          /* момент последней смены состояния HAT, HAL_GetTick() */
static uint32_t s_hat_awake_ms;    /* всего не спал, мс (без текущего интервала) */
static uint32_t s_hat_asleep_ms;   /* всего спал, мс (без текущего интервала) */
static uint32_t s_hat_wakes;       /* сколько раз просыпался */

static void hat_sleep(const char *why)
{
    if (purrgo_hat_asleep()) {
        return;
    }
    const uint32_t now = HAL_GetTick();
    const uint32_t awake = now - s_hat_t0;

    purrgo_hat_sleep_lines();
    s_hat_awake_ms += awake;
    s_hat_t0 = now;
    PURRGO_LOGD("E-Ink: HAT sleep (%s), was awake %lu ms; total awake %lu s, asleep %lu s, wakes %lu\r\n", why,
                (unsigned long)awake, (unsigned long)(s_hat_awake_ms / 1000U),
                (unsigned long)(s_hat_asleep_ms / 1000U), (unsigned long)s_hat_wakes);
}

static void hat_wake(void)
{
    if (!purrgo_hat_asleep()) {
        return;
    }
    const uint32_t now = HAL_GetTick();
    const uint32_t asleep = now - s_hat_t0;

    purrgo_hat_wake_lines();
    s_hat_asleep_ms += asleep;
    s_hat_t0 = now;
    s_hat_wakes++;
    PURRGO_LOGD("E-Ink: HAT wake, was asleep %lu ms\r\n", (unsigned long)asleep);
}

static void invalidate_panel(void)
{
    s_hw = HW_OFF;
    s_ram_lost = false;
    s_img_valid = false;
}

/*
 * Оборвать операцию библиотеки. epd4g_abort() сбрасывает её признак «аналог включён», но саму панель не трогает:
 * если операция оборвана при включённом аналоге, он остаётся включённым, а обычный epd4g_power_off() после
 * этого ничего не пошлёт. Поэтому до сна HAT аналог выключается принудительно (s_analog_unsure: poll_core(),
 * disable_now(), display_eink_sleep()). Аналог не держим включённым: это перегрузка и риск неисправности панели.
 * Если HAT уже спит, аналог был выключен до сна (hat_power.h) и принудительное выключение не нужно.
 */
static void panel_abort(void)
{
    epd4g_abort();
    s_analog_unsure = !purrgo_hat_asleep();
}

static bool request_pending(void)
{
    return s_req_full || s_req_region;
}

/* Отключить панель: операция прервана, запросы сняты, HAT в сон; обновления больше не запускаются. */
static void disable_now(void)
{
    panel_abort();
    if (s_analog_unsure) {
        /* Блокирующе: линии HAT гасим только после выключения аналога. Ошибка (панель не отвечает) здесь
         * уже неважна: дисплей отключается насовсем, а RST = 0 - последнее средство. */
        (void)epd4g_force_power_off();
        s_analog_unsure = false;
    }
    s_op = OP_NONE;
    s_req_full = false;
    s_req_region = false;
    s_have_retry = false;
    invalidate_panel();
    hat_sleep("disabled");
    s_disabled = true;
    s_disable_pending = false;
    PURRGO_LOGE("E-Ink: display switched off after a fault\r\n");
}

static bool disable_due(uint32_t now)
{
    if (time_reached(now, s_disable_deadline)) {
        return true;
    }
    return time_reached(now, s_disable_not_before) && !request_pending() && s_op == OP_NONE &&
           !epd4g_is_busy() && (purrgo_hat_asleep() || s_hw == HW_OFF);
}

static void op_done(int rc, uint32_t now)
{
    const eink_op_t op = s_op;
    s_op = OP_NONE;
    s_idle_since = now;

    if (op == OP_FORCEOFF) {
        /* Аналог выключен принудительно (при ошибке панель не отвечает, RST = 0 - последнее средство). Эпизод
         * сбоя не закрываем: повтор прерванной операции ещё впереди. Линии гасим: следующий запрос их вернёт. */
        s_analog_unsure = false;
        hat_sleep("force-off");
        if (rc != EPD4G_OK) {
            purrgo_hw_fault(PURRGO_HWF_DISPLAY, "E-Ink analog power-off failed, rc=%d", rc);
        }
        return;
    }

    if (rc != EPD4G_OK) {
        purrgo_hw_fault(PURRGO_HWF_DISPLAY, "E-Ink op %d failed, rc=%d, panel will be re-initialised", (int)op, rc);
        panel_abort();
        invalidate_panel();
        if (op == OP_FULL || op == OP_PARTIAL) {
            /* Кадр на панель не попал (флаги запроса сняты при старте): повторить полным. */
            s_req_full = true;
        }
        s_retry_at = now + EINK_RETRY_DELAY_MS;
        s_have_retry = true;
        if (s_disable_pending && time_reached(now, s_disable_not_before)) {
            disable_now();   /* последняя попытка показать причину не удалась */
        }
        return;
    }
    purrgo_hw_fault_clear(PURRGO_HWF_DISPLAY);   /* операция панели прошла: эпизод сбоя закончен */

    switch (op) {
        case OP_INIT:
            s_hw = (s_op_mode == DISPLAY_MODE_GRAY4) ? HW_GRAY : HW_MONO;
            s_ram_lost = false;
            break;
        case OP_POWEROFF:
            /* Аналог выключен: HAT можно усыпить, картинка на панели остаётся, RAM контроллера - нет. */
            hat_sleep("idle");
            s_ram_lost = true;
            break;
        default:
            break;
    }
}

/* Запуск операции; rc != OK - сразу ошибка, !busy после OK - завершилась мгновенно. */
static void op_started(eink_op_t op, display_mode_t mode, int rc, uint32_t now)
{
    s_op = op;
    s_op_mode = mode;
    if (rc != EPD4G_OK || !epd4g_is_busy()) {
        op_done(rc, now);
    }
}

static bool awake_for(display_mode_t mode)
{
    return !s_ram_lost && ((mode == DISPLAY_MODE_GRAY4) ? (s_hw == HW_GRAY) : (s_hw == HW_MONO));
}

/*
 * 1 bit: в s_prev попадает то, что реально показано на стекле. Частичное обновление меняет окно r, расширенное
 * по X до 8 пикселей (одна колонка контроллера - 8 пикселей = 2 байта кадра 2 bpp); остальное в s_prev не трогаем:
 * в s_fb оно могло измениться без запроса обновления.
 */
static void mono_shown_update(const epd4g_rect_t *r)
{
    const int x0 = (r->x0 & ~7) / 4;                  /* первый байт строки (4 пикселя на байт) */
    const int x1 = ((r->x1 | 7) / 4);
    const int last = EPD4G_WIDTH / 4 - 1;
    const int xe = (x1 > last) ? last : x1;

    for (int y = r->y0; y <= r->y1; y++) {
        const size_t o = (size_t)y * (EPD4G_WIDTH / 4) + (size_t)x0;
        memcpy(&s_prev[o], &s_fb[o], (size_t)(xe - x0 + 1));
    }
}

/* Взять из очереди следующий шаг и запустить его. Библиотека свободна. */
static void start_next(uint32_t now)
{
    if (!request_pending()) {
        return;
    }
    if (s_have_retry && !time_reached(now, s_retry_at)) {
        return;
    }
    s_have_retry = false;

    /* Линии HAT возвращаем всегда: до init/restore (они делают сброс панели) её никто не трогает. */
    hat_wake();

    const display_mode_t mode = s_target_mode;
    /* Лимит частичных подряд здесь не проверяется: его контролирует epd4g. */
    const bool need_full = s_req_full || !s_img_valid || s_img_mode != mode;

    if (need_full) {
        if (!awake_for(mode)) {
            op_started(OP_INIT, mode,
                       (mode == DISPLAY_MODE_GRAY4) ? epd4g_start_init()
                                                    : epd4g_start_bw_init(PURRGO_EINK_MONO_FULL_MODE),
                       now);
            return;
        }
        const int rc = (mode == DISPLAY_MODE_GRAY4)
                     ? epd4g_start_full(s_fb, PURRGO_EINK_GRAY_FULL_MODE)
                     : epd4g_start_bw_full(s_fb, EPD4G_SRC_2BPP, PURRGO_EINK_MONO_FULL_MODE);
        if (rc == EPD4G_OK) {
            /* Кадр уже зафиксирован: данные берутся из s_fb, пока data_busy. */
            memcpy(s_prev, s_fb, sizeof(s_prev));
            s_req_full = false;
            s_req_region = false;
            s_img_valid = true;
            s_img_mode = mode;
        }
        op_started(OP_FULL, mode, rc, now);
        return;
    }

    /* Частичное обновление: картинка этого режима на панели известна. */
    if (mode == DISPLAY_MODE_GRAY4) {
        if (!awake_for(mode)) {
            op_started(OP_INIT, mode, epd4g_start_init(), now);
            return;
        }
        uint32_t changed = 0;
        const int rc = epd4g_start_partial_diff(s_prev, s_fb, NULL, &changed);
        if (rc == EPD4G_OK) {
            s_req_region = false;
            if (changed != 0U) {
                /* Если лимит исчерпан, библиотека выполнит полное обновление этого же кадра:
                 * на панели в любом случае будет s_fb. */
                memcpy(s_prev, s_fb, sizeof(s_prev));
            }
            /* При changed == 0 библиотека ставит пустое задание (epd4g_start_noop()): оно
             * завершается в следующем epd4g_poll(). Его нужно довести до конца, иначе
             * библиотека останется занятой и следующий start вернёт EPD4G_ERR_BUSY. */
        }
        op_started(OP_PARTIAL, mode, rc, now);
    } else {
        if (!awake_for(mode)) {
            /* HAT спал: init и картинка, которая сейчас на стекле (s_prev), в обе плоскости RAM, без вспышки. */
            op_started(OP_INIT, mode, epd4g_start_bw_restore(s_prev, EPD4G_SRC_2BPP), now);
            return;
        }
        const epd4g_rect_t r = { s_rx0, s_ry0, s_rx1, s_ry1 };
        const int full_due = epd4g_full_due();   /* лимит исчерпан: библиотека обновит полным весь кадр */
        const int rc = epd4g_start_bw_partial(s_fb, EPD4G_SRC_2BPP, &r);
        if (rc == EPD4G_OK) {
            s_req_region = false;
            if (full_due != 0) {
                memcpy(s_prev, s_fb, sizeof(s_prev));
            } else {
                mono_shown_update(&r);
            }
        }
        op_started(OP_PARTIAL, mode, rc, now);
    }
}

/* Пора усыплять HAT: панель инициализирована и не спит, запросов нет, простой достаточный, пауза не короткая. */
/*
 * Короткая пауза: сообщено, что следующее обновление не раньше чем через время, меньшее порога окупаемости сна.
 * Сравнение в момент решения о сне, а не в момент подсказки: часть паузы уходит на само обновление и простой.
 * Когда срок прошёл, а запроса нет, обновление не пришло (данные не изменились): пауза снова неизвестна.
 */
static bool pause_is_short(uint32_t now)
{
    if (!s_pause_known || time_reached(now, s_pause_until)) {
        return false;
    }
    return (uint32_t)(s_pause_until - now) < PURRGO_EINK_HAT_SLEEP_MIN_MS;
}

static bool hat_sleep_due(uint32_t now)
{
    return !request_pending() && (s_hw != HW_OFF) && !s_ram_lost && !pause_is_short(now) &&
           time_reached(now, s_idle_since + PURRGO_EINK_SLEEP_AFTER_MS);
}

static bool hat_watchdog_due(uint32_t now)
{
    return !purrgo_hat_asleep() && s_op == OP_NONE && !s_analog_unsure && !request_pending() && !pause_is_short(now) &&
           time_reached(now, s_idle_since + PURRGO_EINK_SLEEP_AFTER_MS + PURRGO_EINK_HAT_WATCHDOG_MS);
}

static void poll_core(bool allow_sleep)
{
    const uint32_t now = HAL_GetTick();

    if (s_disabled) {
        return;
    }
    if (s_disable_pending && disable_due(now)) {
        disable_now();
        return;
    }

    /*
     * epd4g_poll() вызывается всегда, не только при своей операции: именно он запускает
     * автоматическое выключение питания панели после простоя. Это обычное задание
     * (~0,3 с, epd4g_is_busy() == 1, молчаливое: epd4g_result() не меняется), и пока оно
     * идёт, любой epd4g_start_*() вернул бы EPD4G_ERR_BUSY (в op_started() это ошибка).
     */
    epd4g_poll();
    if (epd4g_is_busy()) {
        return;
    }
    if (s_op != OP_NONE) {
        op_done(epd4g_result(), now);
    }

    /* Операция оборвана: аналог выключаем принудительно, до повтора и до сна HAT. */
    if (s_analog_unsure) {
        op_started(OP_FORCEOFF, s_img_mode, epd4g_start_force_power_off(), now);
        return;
    }

    start_next(now);
    if (s_op != OP_NONE) {
        return;
    }

    /* Простой: сон HAT (питание аналоговой части уже снял epd4g, OP_POWEROFF это проверяет). */
    if (allow_sleep && hat_sleep_due(now)) {
        op_started(OP_POWEROFF, s_img_mode, epd4g_start_power_off(), now);
        return;
    }

    /*
     * Страховка от неучтённого состояния: HAT не спит, запросов и операций нет, а hat_sleep_due() сон так и не
     * назначил (например s_hw == HW_OFF при бодрствующем HAT). Принудительный сон: аналог выключается через
     * OP_FORCEOFF, картинка на панели остаётся (s_img_valid не трогаем), следующий запрос начнётся с init/restore.
     */
    if (allow_sleep && hat_watchdog_due(now)) {
        PURRGO_LOGW("E-Ink: HAT awake in idle for %lu ms (hw=%d ram_lost=%d pause_known=%d), forcing sleep\r\n",
                    (unsigned long)(now - s_idle_since), (int)s_hw, (int)s_ram_lost, (int)s_pause_known);
        s_analog_unsure = true;
        s_hw = HW_OFF;
    }
}

/* -------------------------------- API ------------------------------------ */

void display_eink_init(const uint8_t *framebuffer)
{
    s_fb = framebuffer;

    /* Панель не принимает SPI на скорости, выбранной CubeMX для SPI1. */
    hspi1.Init.BaudRatePrescaler = PURRGO_EINK_SPI_PRESCALER;
    (void)HAL_SPI_DeInit(&hspi1);
    (void)HAL_SPI_Init(&hspi1);

    epd4g_set_partials_before_full(PURRGO_EINK_GRAY_PARTIALS_BEFORE_FULL,
                                   PURRGO_EINK_MONO_PARTIALS_BEFORE_FULL);

    memset(s_prev, 0, sizeof(s_prev));
    s_req_full = false;
    s_req_region = false;
    s_op = OP_NONE;
    s_have_retry = false;
    s_pause_known = false;
    s_idle_since = HAL_GetTick();
    invalidate_panel();
}

void display_eink_set_mode(display_mode_t mode)
{
    if (mode != s_target_mode) {
        s_target_mode = mode;
        s_req_full = true;     /* смена режима панели - только полным обновлением */
    }
}

void display_eink_set_next_update_hint(uint32_t ms)
{
    s_pause_known = (ms != DISPLAY_EINK_PAUSE_UNKNOWN);
    s_pause_until = HAL_GetTick() + ms;
}

void display_eink_request_full(void)
{
    if (s_disabled) {
        return;
    }
    s_req_full = true;
    s_pause_known = false;
}

void display_eink_request_region(int16_t x, int16_t y, int16_t w, int16_t h)
{
    if (s_disabled) {
        return;
    }
    if (w <= 0 || h <= 0) {
        return;
    }
    s_pause_known = false;
    const int16_t x1 = (int16_t)(x + w - 1);
    const int16_t y1 = (int16_t)(y + h - 1);
    if (!s_req_region) {
        s_rx0 = x;  s_ry0 = y;  s_rx1 = x1;  s_ry1 = y1;
        s_req_region = true;
        return;
    }
    if (x < s_rx0)  { s_rx0 = x; }
    if (y < s_ry0)  { s_ry0 = y; }
    if (x1 > s_rx1) { s_rx1 = x1; }
    if (y1 > s_ry1) { s_ry1 = y1; }
}

void display_eink_poll(void)
{
    poll_core(true);
}

bool display_eink_data_busy(void)
{
    return epd4g_data_busy() != 0;
}

bool display_eink_is_busy(void)
{
    return s_op != OP_NONE || request_pending() || s_analog_unsure;
}

/* Сколько осталось до момента t (0 - уже наступил). */
static uint32_t left_ms(uint32_t now, uint32_t t)
{
    return time_reached(now, t) ? 0U : (uint32_t)(t - now);
}

static uint32_t wait_ms_core(bool *on_busy)
{
    const uint32_t now = HAL_GetTick();
    uint32_t ms = DISPLAY_EINK_WAIT_FOREVER;
    int busy = 0;

    *on_busy = false;

    if (epd4g_is_busy()) {
        /* Задание в библиотеке: она сама знает, чего ждёт (BUSY, таймер или отправка данных по SPI). */
        ms = epd4g_wait_hint(&busy);
        *on_busy = (busy != 0);
        return ms;
    }

    /* Библиотека свободна. Операция, завершившаяся у неё, закрывается следующим display_eink_poll(). */
    if (s_op != OP_NONE || s_analog_unsure) {
        return 0U;
    }

    /* Автоматическое выключение питания панели (epd4g_poll() запускает его после простоя). */
    ms = epd4g_wait_hint(&busy);

    if (request_pending()) {
        if (s_have_retry) {
            const uint32_t l = left_ms(now, s_retry_at);
            return (l < ms) ? l : ms;
        }
        return 0U;                      /* start_next() запустит операцию в ближайшем poll */
    }

    /*
     * Простой: сон HAT через PURRGO_EINK_SLEEP_AFTER_MS. Короткая пауза сон откладывает: проснуться надо к
     * концу срока, чтобы пересмотреть решение (пауза после срока неизвестна, а запроса может и не быть).
     */
    if ((s_hw != HW_OFF) && !s_ram_lost) {
        uint32_t l = left_ms(now, s_idle_since + PURRGO_EINK_SLEEP_AFTER_MS);
        if (pause_is_short(now)) {
            const uint32_t lp = left_ms(now, s_pause_until);
            if (lp > l) {
                l = lp;
            }
        }
        if (l < ms) {
            ms = l;
        }
    }

    /* Страховка сна HAT (hat_watchdog_due()): проснуться к её сроку, даже если сон HAT не назначен. */
    if (!purrgo_hat_asleep() && !pause_is_short(now)) {
        const uint32_t l = left_ms(now, s_idle_since + PURRGO_EINK_SLEEP_AFTER_MS + PURRGO_EINK_HAT_WATCHDOG_MS);

        if (l < ms) {
            ms = l;
        }
    }
    return ms;
}

void display_eink_set_partial_limits(unsigned gray, unsigned mono)
{
    epd4g_set_partials_before_full((gray != 0U) ? gray : PURRGO_EINK_GRAY_PARTIALS_BEFORE_FULL,
                                   (mono != 0U) ? mono : PURRGO_EINK_MONO_PARTIALS_BEFORE_FULL);
}

uint8_t display_eink_partial_count(void)
{
    const unsigned n = epd4g_partials_since_full();
    return (uint8_t)((n > 255U) ? 255U : n);
}

void display_eink_forget_image(void)
{
    s_img_valid = false;
}

void display_eink_wait(void)
{
    const uint32_t start = HAL_GetTick();

    while (display_eink_is_busy()) {
        if (HAL_GetTick() - start > EINK_WAIT_LIMIT_MS) {
            purrgo_hw_fault(PURRGO_HWF_DISPLAY, "E-Ink wait timeout, dropping pending update");
            panel_abort();
            s_op = OP_NONE;
            s_req_full = false;
            s_req_region = false;
            invalidate_panel();
            break;
        }
        poll_core(false);
        HAL_Delay(1);
    }
}

/* Ожидание с учётом срока отключения: цикл должен проснуться и отключить панель вовремя. */
uint32_t display_eink_wait_ms(bool *on_busy)
{
    if (s_disabled) {
        *on_busy = false;
        return DISPLAY_EINK_WAIT_FOREVER;
    }
    uint32_t ms = wait_ms_core(on_busy);

    if (s_disable_pending) {
        const uint32_t left = left_ms(HAL_GetTick(), s_disable_deadline);

        if (left < ms) {
            ms = left;
        }
    }
    return ms;
}

void display_eink_disable_on_fault(void)
{
    if (s_disabled || s_disable_pending) {
        return;
    }
    const uint32_t now = HAL_GetTick();

    s_disable_pending = true;
    s_disable_not_before = now + EINK_DISABLE_GRACE_MS;
    s_disable_deadline = now + EINK_DISABLE_DEADLINE_MS;
}

bool display_eink_is_disabled(void)
{
    return s_disabled;
}

void display_eink_sleep(void)
{
    if (s_disabled) {
        return;
    }
    display_eink_wait();
    (void)epd4g_wait();        /* автоматическое выключение питания, если оно ещё идёт: иначе power off вернёт ERR_BUSY */
    if (s_analog_unsure) {
        /* Операция была оборвана: библиотека не знает, включён ли аналог, обычный power_off ничего не пошлёт. */
        if (epd4g_force_power_off() == EPD4G_OK) {
            s_analog_unsure = false;
            hat_sleep("power-off, forced");
            s_ram_lost = true;
        }
    } else if (s_hw != HW_OFF && !s_ram_lost) {
        if (epd4g_power_off() == EPD4G_OK) {   /* блокирующий */
            hat_sleep("power-off");
            s_ram_lost = true;
        }
    }

    /*
     * Страховка: HAT всё ещё не спит (power_off не прошёл, панель не была инициализирована, состояние не
     * сходится). Аналог выключаем принудительно и усыпляем HAT в любом случае: прибор выключается, а
     * бодрствующий HAT - это 2 мА и (если аналог остался включённым) риск для панели.
     */
    if (!purrgo_hat_asleep()) {
        PURRGO_LOGW("E-Ink: HAT awake at power-down (hw=%d ram_lost=%d analog_unsure=%d), forcing sleep\r\n",
                    (int)s_hw, (int)s_ram_lost, (int)s_analog_unsure);
        (void)epd4g_force_power_off();         /* при ошибке RST = 0 - последнее средство */
        s_analog_unsure = false;
        hat_sleep("power-off fallback");
        s_ram_lost = true;
    }
}

void display_eink_hat_off_after_reset(void)
{
    /* До display_eink_init(): делитель SPI1 ещё из CubeMX, панель его не принимает. */
    hspi1.Init.BaudRatePrescaler = PURRGO_EINK_SPI_PRESCALER;
    (void)HAL_SPI_DeInit(&hspi1);
    (void)HAL_SPI_Init(&hspi1);

    /* После аварийного сброса аналог мог остаться включённым (обновление прервано), библиотека об этом не знает.
     * Выключаем его принудительно, и только потом гасим линии HAT. При ошибке RST = 0 - последнее средство. */
    int rc = epd4g_force_power_off();

    if (rc != EPD4G_OK) {
        PURRGO_LOGW("E-Ink: forced analog off after reset failed (%d), retry\r\n", rc);
        rc = epd4g_force_power_off();
    }
    if (rc != EPD4G_OK) {
        PURRGO_LOGE("E-Ink: analog off after reset failed (%d), HAT is forced to sleep (RST = 0)\r\n", rc);
    }
    hat_sleep("after reset");
}
