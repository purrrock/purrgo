/*
 * Host-тест слоя очереди E-Ink (stm32/port/display/display_eink.c) поверх
 * настоящей библиотеки epd4g и простой модели панели за портом:
 * считаются сброс (reset), активации обновления (0x20), deep sleep (0x10/0x01; слой PurrGO им
 * больше не пользуется) и объём переданных SPI-данных. Сон HAT изображает заглушка fake_hat_power.c
 * (RAM контроллера модель не теряет). Время виртуальное.
 */
#include <stdio.h>
#include <string.h>

#include "display_eink.h"
#include "epd4g.h"
#include "epd4g_port.h"
#include "hat_power.h"
#include "main.h"

int fake_hat_sleeps(void);   /* fake_hat_power.c */
int fake_hat_wakes(void);
#include "spi.h"

static int g_fail;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

/* ------------------------------ модель панели ----------------------------- */
static uint32_t now_ms;
static int      dc, rst_pulses, activations, sleeps, last_cmd = -1;
static long     spi_bytes;
static uint32_t busy_until;
static int      busy_stuck;
static uint32_t stuck_until;      /* BUSY завис до этого момента (время, а не флаг: отпускается само) */
static int      analog_on;        /* аналог панели включён: 0x22 0xC4 включает, 0x83/0xC7/0xF7 выключают */
static int      power_off_cmds;   /* принудительные и обычные 0x22 0x83 */
static int      sleep_with_analog_on;   /* HAT уснул при включённом аналоге: нарушение правила hat_power.h */
extern void   (*fake_hat_sleep_hook)(void);   /* fake_hat_power.c */
static void     on_hat_sleep(void) { if (analog_on) { sleep_with_analog_on++; } }
static int      prev_rst = 1;

SPI_HandleTypeDef hspi1;
int HAL_SPI_DeInit(SPI_HandleTypeDef *h) { (void)h; return 0; }
int HAL_SPI_Init(SPI_HandleTypeDef *h) { (void)h; return 0; }
uint32_t HAL_GetTick(void) { return now_ms; }
void HAL_Delay(uint32_t ms) { now_ms += ms; }

void epd4g_port_gpio_rst(int l) { if (prev_rst && !l) { rst_pulses++; } prev_rst = l; }
void epd4g_port_gpio_dc(int l) { dc = l; }
void epd4g_port_gpio_cs(int l) { (void)l; }
int epd4g_port_gpio_busy(void)
{
    return busy_stuck || (int32_t)(now_ms - busy_until) < 0 || (int32_t)(now_ms - stuck_until) < 0;
}
void epd4g_port_delay_ms(uint32_t ms) { now_ms += ms; }
uint32_t epd4g_port_tick_ms(void) { return now_ms; }
int epd4g_port_spi_write(const uint8_t *d, size_t n)
{
    spi_bytes += (long)n;
    if (!dc) {
        for (size_t i = 0; i < n; i++) {
            last_cmd = d[i];
            if (d[i] == 0x20) { activations++; busy_until = now_ms + 800U; }
            if (d[i] == 0x12) { busy_until = now_ms + 5U; }
        }
    } else if (last_cmd == 0x10 && n == 1 && d[0] == 0x01) {
        sleeps++;
    } else if (last_cmd == 0x22 && n == 1) {
        if (d[0] == 0xC4) { analog_on = 1; }
        else if (d[0] == 0x83 || d[0] == 0xC7 || d[0] == 0xF7) { analog_on = 0; }
        if (d[0] == 0x83) { power_off_cmds++; }
    }
    return 0;
}

/* ------------------------------- helpers ---------------------------------- */
static uint8_t fb[EPD4G_FB_BYTES];

static void settle(uint32_t max_ms)
{
    for (uint32_t i = 0; i < max_ms && display_eink_is_busy(); i++) {
        now_ms++;
        display_eink_poll();
    }
}

static void idle_for(uint32_t ms)
{
    for (uint32_t i = 0; i < ms; i++) { now_ms++; display_eink_poll(); }
}

static void set_px(int x, int y, uint8_t c)
{
    int idx = y * EPD4G_WIDTH + x, sh = (3 - (idx & 3)) * 2;
    fb[idx >> 2] = (uint8_t)((fb[idx >> 2] & ~(3 << sh)) | (c << sh));
}

typedef struct { int rst, act, slp; long bytes; } snap_t;
static snap_t snap(void) { snap_t s = { rst_pulses, activations, sleeps, spi_bytes }; return s; }

int main(void)
{
    memset(fb, 0xFF, sizeof(fb));
    fake_hat_sleep_hook = on_hat_sleep;
    display_eink_init(fb);
    CHECK(hspi1.Init.BaudRatePrescaler == SPI_BAUDRATEPRESCALER_8);
    display_eink_set_partial_limits(8U, 5U);   /* сценарий ниже рассчитан на лимит 8; значения по умолчанию другие */

    /* 1. Первое обновление - полное, 1 bit. */
    display_eink_set_mode(DISPLAY_MODE_MONO);
    display_eink_request_full();
    snap_t a = snap();
    settle(20000);
    snap_t b = snap();
    CHECK(!display_eink_is_busy());
    CHECK(b.rst > a.rst);
    CHECK(b.act > a.act);

    /* 2. Частичное 1 bit: без init, одна активация, мало данных. */
    a = snap();
    for (int y = 100; y < 124; y++) for (int x = 10; x < 34; x++) set_px(x, y, 0);
    display_eink_request_region(10, 100, 24, 24);
    settle(20000);
    b = snap();
    CHECK(b.act == a.act + 1);
    CHECK(b.bytes - a.bytes < 1500);
    CHECK(display_eink_partial_count() == 1);

    /* 3. Запрос в 4 gray во время работы 1 bit: смена режима = init + полное. */
    display_eink_set_mode(DISPLAY_MODE_GRAY4);
    display_eink_request_full();
    a = snap();
    settle(20000);
    b = snap();
    CHECK(b.act > a.act);
    CHECK(b.rst > a.rst);               /* смена режима: init */
    CHECK(display_eink_partial_count() == 0);

    /* 4. Частичное 4 gray: только изменившиеся пиксели, заметно меньше полного. */
    a = snap();
    for (int y = 50; y < 60; y++) for (int x = 20; x < 30; x++) set_px(x, y, 0);
    display_eink_request_region(20, 50, 10, 10);
    settle(20000);
    b = snap();
    CHECK(b.act > a.act);
    CHECK(b.rst == a.rst);
    CHECK(display_eink_partial_count() == 1);

    /* 5. Тот же кадр ещё раз: изменений нет - панель не трогаем. */
    a = snap();
    display_eink_request_region(0, 0, EPD4G_WIDTH, EPD4G_HEIGHT);
    settle(20000);
    b = snap();
    CHECK(b.act == a.act);
    CHECK(!display_eink_is_busy());
    CHECK(!epd4g_is_busy());            /* пустое задание библиотеки доведено до конца, она свободна */
    CHECK(display_eink_partial_count() == 1);

    /* 5b. Питание панели библиотека снимает сама (EPD4G_AUTO_POWEROFF_MS), раньше deep sleep слоя PurrGO. */
    a = snap();
    idle_for(EPD4G_AUTO_POWEROFF_MS + 50U);
    CHECK(epd4g_is_busy());             /* идёт собственное задание библиотеки (выключение питания) */
    CHECK(!display_eink_is_busy());     /* слой PurrGO про него не знает */

    /* 5c. Запрос во время автоматического выключения питания ждёт его конца: без ERR_BUSY и потерь. */
    set_px(30, 60, 0);
    display_eink_request_region(30, 60, 1, 1);
    settle(20000);
    b = snap();
    CHECK(!display_eink_is_busy());
    CHECK(!epd4g_is_busy());
    CHECK(b.act >= a.act + 2);          /* выключение питания и само обновление */
    CHECK(display_eink_partial_count() == 2);

    /* 6. Простой > 1 с: сон HAT; следующее частичное будит (init), но остаётся частичным. */
    a = snap();
    const int hat_sleeps6 = fake_hat_sleeps(), hat_wakes6 = fake_hat_wakes();
    idle_for(4000);   /* 1 с простоя + power off (в модели ~1 с) */
    b = snap();
    CHECK(fake_hat_sleeps() == hat_sleeps6 + 1);
    CHECK(purrgo_hat_asleep());
    CHECK(b.slp == a.slp);                         /* deep sleep панели (0x10) не используется */
    {
        bool ob6 = true;
        CHECK(display_eink_wait_ms(&ob6) == DISPLAY_EINK_WAIT_FOREVER);   /* HAT спит: МК может уйти в Stop 2 */
        CHECK(!ob6);
    }
    a = snap();
    for (int y = 70; y < 80; y++) for (int x = 40; x < 50; x++) set_px(x, y, 1);
    display_eink_request_region(40, 70, 10, 10);
    settle(20000);
    b = snap();
    CHECK(b.rst > a.rst);                          /* разбудили: init */
    CHECK(fake_hat_wakes() == hat_wakes6 + 1);
    CHECK(!purrgo_hat_asleep());
    CHECK(display_eink_partial_count() == 3);      /* но обновление частичное */

    /* 7. Лимит частичных подряд (здесь задан 8): девятое - полное. */
    for (int i = 0; i < 5; i++) {
        set_px(100 + i, 200, (uint8_t)(i & 3));
        set_px(100 + i, 201, 0);
        display_eink_request_region(100, 200, 8, 2);
        settle(20000);
    }
    CHECK(display_eink_partial_count() == 8);
    set_px(150, 220, 0);
    display_eink_request_region(150, 220, 1, 1);
    settle(20000);
    CHECK(display_eink_partial_count() == 0);      /* выполнено полное */

    /* 8. data_busy снимается раньше конца волны: можно рендерить, запрос встаёт в очередь. */
    display_eink_request_full();
    int data_released_while_busy = 0, guard = 0;
    while (display_eink_is_busy() && guard++ < 20000) {
        now_ms++;
        display_eink_poll();
        if (!display_eink_data_busy() && display_eink_is_busy()) { data_released_while_busy = 1; break; }
    }
    CHECK(data_released_while_busy);
    set_px(1, 1, 0);                               /* рендер во время волны */
    display_eink_request_region(1, 1, 1, 1);       /* ставится в очередь */
    CHECK(display_eink_is_busy());
    a = snap();
    settle(20000);
    b = snap();
    CHECK(b.act >= a.act + 1);
    CHECK(!display_eink_is_busy());

    /* 9. Ошибка (BUSY завис): таймаут, потом восстановление init + полное. */
    a = snap();
    busy_stuck = 1;
    set_px(5, 5, 0);
    display_eink_request_region(5, 5, 1, 1);
    for (int i = 0; i < 12000; i++) { now_ms++; display_eink_poll(); }
    busy_stuck = 0;
    settle(40000);
    b = snap();
    CHECK(!display_eink_is_busy());
    CHECK(b.rst > a.rst);                          /* панель заново проинициализирована */
    CHECK(display_eink_partial_count() == 0);      /* и обновлена полным кадром */

    /* 9b. Лимит по умолчанию: после каждых 10 частичных - полное (4 gray и 1 bit). */
    display_eink_set_partial_limits(0U, 0U);
    for (int pass = 0; pass < 2; pass++) {
        display_eink_set_mode(pass == 0 ? DISPLAY_MODE_GRAY4 : DISPLAY_MODE_MONO);
        display_eink_request_full();
        settle(40000);
        CHECK(display_eink_partial_count() == 0);
        for (int i = 0; i < 10; i++) {
            set_px(60 + i, 120 + pass, 0);
            display_eink_request_region((int16_t)(60 + i), (int16_t)(120 + pass), 1, 1);
            settle(20000);
            CHECK(display_eink_partial_count() == (uint8_t)(i + 1));
        }
        set_px(80, 120 + pass, 0);
        display_eink_request_region(80, (int16_t)(120 + pass), 1, 1);
        settle(20000);
        CHECK(display_eink_partial_count() == 0);      /* одиннадцатое - полное */
    }

    /*
     * 9b. Сон HAT в 1 bit и подсказка о паузе (срок, не длительность): если к моменту решения о сне до срока
     * меньше 1500 мс, HAT не засыпает и дисплей будит МК к сроку; после срока без запроса пауза неизвестна, и HAT
     * засыпает. Следующее частичное обновление идёт через restore (сброс, init и картинка в RAM без вспышки: без
     * лишней активации) и остаётся частичным; подсказка запросом забывается. Длинная пауза сну не мешает.
     */
    {
        bool ob9 = false;

        display_eink_set_mode(DISPLAY_MODE_MONO);
        display_eink_request_full();
        settle(40000);
        set_px(20, 20, 0);
        display_eink_request_region(20, 20, 1, 1);
        settle(20000);
        const uint8_t pc9 = display_eink_partial_count();

        display_eink_set_next_update_hint(2000U);
        int hs = fake_hat_sleeps();
        idle_for(1500);                                /* до срока ~500 мс: короткая пауза */
        CHECK(fake_hat_sleeps() == hs);
        CHECK(!purrgo_hat_asleep());
        CHECK(display_eink_wait_ms(&ob9) != DISPLAY_EINK_WAIT_FOREVER);   /* проснуться к сроку */

        idle_for(4000);                                /* срок прошёл, запроса нет: пауза неизвестна */
        CHECK(fake_hat_sleeps() == hs + 1);
        CHECK(purrgo_hat_asleep());
        CHECK(display_eink_wait_ms(&ob9) == DISPLAY_EINK_WAIT_FOREVER);

        set_px(40, 40, 0);
        display_eink_request_region(40, 40, 1, 1);
        a = snap();
        const int hw = fake_hat_wakes();
        settle(20000);
        b = snap();
        CHECK(fake_hat_wakes() == hw + 1);
        CHECK(!purrgo_hat_asleep());
        CHECK(b.rst > a.rst);                          /* restore: аппаратный сброс */
        CHECK(b.act == a.act + 1);                     /* одна активация: само частичное обновление */
        CHECK(display_eink_partial_count() == (uint8_t)(pc9 + 1));

        hs = fake_hat_sleeps();
        display_eink_set_next_update_hint(5000U);      /* длинная пауза: сон окупается */
        idle_for(2500);
        CHECK(fake_hat_sleeps() == hs + 1);
        display_eink_request_full();                   /* разбудить для следующего сценария */
        settle(40000);
    }

    /* 10. Выключение: блокирующий sleep дожидается поставленного full и усыпляет HAT. */
    display_eink_request_full();
    a = snap();
    const int hat_sleeps10 = fake_hat_sleeps();
    display_eink_sleep();
    b = snap();
    CHECK(!display_eink_is_busy());
    CHECK(b.act > a.act);
    CHECK(fake_hat_sleeps() == hat_sleeps10 + 1);
    CHECK(purrgo_hat_asleep());

    /*
     * 10b. Заставка (загрузочный баннер): после display_eink_forget_image() первый запрос области
     * выполняется полным обновлением, а не частичным поверх заставки. Без забывания - частичным.
     */
    display_eink_set_mode(DISPLAY_MODE_GRAY4);
    display_eink_request_full();
    settle(40000);
    set_px(10, 10, 0);
    display_eink_request_region(10, 10, 1, 1);
    settle(20000);
    CHECK(display_eink_partial_count() == 1);      /* без забывания - частичное */
    display_eink_request_full();
    settle(40000);
    CHECK(display_eink_partial_count() == 0);
    display_eink_forget_image();
    CHECK(!display_eink_is_busy());                /* сама по себе обновление не запрашивает */
    set_px(11, 11, 0);
    display_eink_request_region(11, 11, 1, 1);
    a = snap();
    settle(40000);
    b = snap();
    CHECK(b.act > a.act);
    CHECK(display_eink_partial_count() == 0);      /* выполнено полное */
    CHECK(b.bytes - a.bytes > 5000);               /* и целым кадром */

    /*
     * 11. Сон по подсказке display_eink_wait_ms(): те же операции, но время идёт только скачками на
     * срок из подсказки (или до спада BUSY). Должно дойти до сна HAT и затем «ждать нечего»,
     * причём заметно меньшим числом опросов, чем при опросе раз в мс.
     */
    {
        bool ob = false;
        long polls = 0, busy_sleeps = 0, timer_sleeps = 0;

        const int hat_sleeps11 = fake_hat_sleeps();

        display_eink_set_mode(DISPLAY_MODE_MONO);
        display_eink_request_full();
        a = snap();
        for (;;) {
            display_eink_poll(); polls++;
            const uint32_t h = display_eink_wait_ms(&ob);
            if (h == DISPLAY_EINK_WAIT_FOREVER) {
                break;
            }
            if (h == 0U) {
                CHECK(!ob);
            } else if (ob) {
                busy_sleeps++;
                if ((int32_t)(busy_until - now_ms) > 0) { now_ms = busy_until; }   /* спад BUSY */
                else { now_ms += h; }
            } else {
                timer_sleeps++;
                now_ms += h;
            }
            if (polls > 20000) { break; }
        }
        b = snap();
        CHECK(polls <= 20000);
        CHECK(!display_eink_is_busy());
        CHECK(b.act > a.act);
        CHECK(fake_hat_sleeps() > hat_sleeps11);   /* сон HAT по таймеру простоя */
        CHECK(busy_sleeps >= 1);                   /* волну ждали по BUSY */
        CHECK(timer_sleeps >= 1);
        CHECK(polls < 400);                        /* опрос раз в мс потребовал бы >1000 */
        bool ob2 = true;
        CHECK(display_eink_wait_ms(&ob2) == DISPLAY_EINK_WAIT_FOREVER && !ob2);
    }

    /*
     * 11b. Страховка сна HAT (hat_watchdog_due()): HAT не спит при s_hw == HW_OFF (display_eink_init() посреди
     * работы), сон HAT сам не назначается. Без запросов через SLEEP_AFTER + WATCHDOG (1 + 5 с) HAT усыпляется
     * принудительно, аналог при этом уже выключен (sleep_with_analog_on считает нарушения ниже).
     * Затем то же при выключении прибора: display_eink_sleep() обязан усыпить HAT, даже если автомат о нём не знает.
     */
    {
        bool ob = false;

        display_eink_set_mode(DISPLAY_MODE_MONO);
        display_eink_request_full();
        settle(40000);
        set_px(50, 50, 0);
        display_eink_request_region(50, 50, 1, 1);
        settle(20000);
        CHECK(!purrgo_hat_asleep());
        display_eink_init(fb);                           /* s_hw = HW_OFF, HAT не спит, сон не назначен */
        display_eink_set_partial_limits(8U, 5U);

        int hs = fake_hat_sleeps();
        idle_for(5000);                                  /* меньше SLEEP_AFTER + WATCHDOG */
        CHECK(fake_hat_sleeps() == hs);
        CHECK(!purrgo_hat_asleep());
        CHECK(display_eink_wait_ms(&ob) != DISPLAY_EINK_WAIT_FOREVER);   /* проснуться к сроку страховки */
        idle_for(3000);
        CHECK(fake_hat_sleeps() == hs + 1);
        CHECK(purrgo_hat_asleep());
        CHECK(!analog_on);
        CHECK(display_eink_wait_ms(&ob) == DISPLAY_EINK_WAIT_FOREVER);

        /* Выключение прибора: HAT бодрствует, автомат о панели ничего не знает. */
        display_eink_set_mode(DISPLAY_MODE_MONO);
        display_eink_request_full();
        settle(40000);
        display_eink_init(fb);
        CHECK(!purrgo_hat_asleep());
        hs = fake_hat_sleeps();
        display_eink_sleep();
        CHECK(fake_hat_sleeps() == hs + 1);
        CHECK(purrgo_hat_asleep());
        CHECK(!analog_on);
        display_eink_request_full();                     /* и обновление после этого работает */
        settle(40000);
        CHECK(!display_eink_is_busy());
        CHECK(!purrgo_hat_asleep());
    }

    /*
     * 12. Правило hat_power.h: HAT засыпает только после выключения аналога. Сбой посреди обновления 4 gray
     * (BUSY завис на 10,5 с, аналог включён командой 0xC4, библиотека по таймауту забывает про него) и заказанное
     * отключение дисплея: disable_now() должен выключить аналог принудительно (0x22 0x83) до сна HAT.
     * Тот же инвариант проверен на всём прогоне выше: sleep_with_analog_on считает нарушения.
     */
    {
        display_eink_set_mode(DISPLAY_MODE_GRAY4);
        display_eink_request_full();
        settle(40000);                                   /* панель в 4 gray и не спит: частичное пойдёт без init */

        const int offs = power_off_cmds;
        stuck_until = now_ms + 10500U;
        set_px(30, 30, 0);
        display_eink_request_region(30, 30, 1, 1);
        display_eink_disable_on_fault();
        for (int i = 0; i < 40000 && !display_eink_is_disabled(); i++) {
            now_ms++;
            display_eink_poll();
            if (i == 100) { CHECK(analog_on); }          /* 0xC4 ушла до зависания BUSY: аналог включён */
        }
        CHECK(display_eink_is_disabled());
        CHECK(power_off_cmds > offs);                    /* аналог выключен принудительно */
        CHECK(!analog_on);
    }
    CHECK(sleep_with_analog_on == 0);

    if (g_fail == 0) { printf("test_display_eink: all passed\n"); return 0; }
    printf("test_display_eink: %d failures\n", g_fail);
    return 1;
}
