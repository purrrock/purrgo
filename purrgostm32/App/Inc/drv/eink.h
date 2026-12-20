/*
 * Драйвер E-Ink HAT (Waveshare 2.7" V2, 176 x 264) поверх библиотеки epd4g.
 *
 * Слой между framebuffer (port/display_hal.c) и epd4g: очередь запроса (одно обновление в работе, остальные сливаются),
 * init панели в нужном режиме (4 gray или 1 bit), полное обновление, питание аналога (epd4g выключает его сам после
 * EPD4G_AUTO_POWEROFF_MS простоя), сон линий HAT (hat_power.h) после простоя. Из старого проекта (old-stm32-final:stm32/port/display/
 * display_eink.c) перенесено только это: частичные обновления, автозамена на полное и контроль сна HAT - шаг 9.1.8,
 * отказ дисплея (hw_health) - шаг 9.1.18.
 *
 * Все обновления неблокирующие: purrgo_eink_request_full() только ставит запрос, а purrgo_eink_poll() (раз за проход
 * главного цикла) продвигает автомат библиотеки (~1 мс максимум за вызов). Блокирующие только purrgo_eink_wait() и
 * purrgo_eink_sleep().
 *
 * Правило этапа 6 (hat_power.h): линии HAT гасятся только после выключения аналога панели; эту очередность держит
 * драйвер, из других мест purrgo_hat_sleep_lines() не вызывать.
 */
#ifndef PURRGO_EINK_H
#define PURRGO_EINK_H

#include <stdbool.h>
#include <stdint.h>

#include "purrgo/display_hal.h"

/* Сколько панель простаивает до сна HAT, мс. Питание аналога epd4g снимает раньше сам (EPD4G_AUTO_POWEROFF_MS = 500). */
#ifndef PURRGO_EINK_SLEEP_AFTER_MS
#define PURRGO_EINK_SLEEP_AFTER_MS 3000U   /* логи 20.12.2026: при 1 с до половины пробуждений HAT приходились на паузу короче 2 с; пробуждение = сброс и init панели ~183 мс */
#endif

/*
 * Частичных обновлений подряд до принудительного полного (сброс «шлейфов»). Значение по умолчанию - библиотеки epd4g
 * (EPD4G_PARTIALS_BEFORE_FULL, EPD4G_BW_PARTIALS_BEFORE_FULL = 10): самотест старого проекта на железе (40 частичных
 * подряд) следов не показал. Применяется в purrgo_eink_init().
 */
#ifndef PURRGO_EINK_GRAY_PARTIALS_BEFORE_FULL
#define PURRGO_EINK_GRAY_PARTIALS_BEFORE_FULL 10U
#endif
#ifndef PURRGO_EINK_MONO_PARTIALS_BEFORE_FULL
#define PURRGO_EINK_MONO_PARTIALS_BEFORE_FULL 10U
#endif

/*
 * Контроль сна HAT: если HAT не спит, операции и запросов нет, а сон не назначен и прошло ещё столько мс сверх
 * PURRGO_EINK_SLEEP_AFTER_MS, это сбой логики. В лог идёт предупреждение, аналог выключается принудительно, HAT
 * засыпает.
 */
#ifndef PURRGO_EINK_HAT_WATCHDOG_MS
#define PURRGO_EINK_HAT_WATCHDOG_MS 5000U
#endif

/*
 * Пауза перед повтором после ошибки, мс, и число неудач подряд, после которого запрос снимается. Каждая неудача - сообщение
 * purrgo_hw_fault(PURRGO_HWF_DISPLAY) (шаг 9.1.19); о неисправности дисплея решает hw_health (4 сбоя за 120 с), поэтому
 * число повторов больше 4: иначе решение откладывалось бы до срока эпизода (90 с).
 */
#define PURRGO_EINK_RETRY_DELAY_MS 2000U
#define PURRGO_EINK_MAX_FAILURES   6U

/* Предел блокирующего ожидания purrgo_eink_wait(), мс. */
#define PURRGO_EINK_WAIT_LIMIT_MS 30000U

/* purrgo_eink_wait_ms(): ждать нечего, purrgo_eink_poll() не нужен, пока не придут новые запросы. */
#define PURRGO_EINK_WAIT_FOREVER 0xFFFFFFFFu

/*
 * Запомнить framebuffer (176 x 264, 2 бита на пиксель, формат epd4g) и подготовить SPI1. Панель и линии HAT не
 * трогаются: init (сброс и регистры) выполняется при первом обновлении, линии возвращаются тогда же.
 */
void purrgo_eink_init(const uint8_t *framebuffer);

/* Режим вывода. Смена режима панели возможна только полным обновлением: следующее обновление станет полным. */
void purrgo_eink_set_mode(display_mode_t mode);

/* Запросить полное обновление (весь экран мигает). Запросы, пришедшие за время обновления, сливаются в один. */
void purrgo_eink_request_full(void);

/*
 * Запросить обновление области (экранные пиксели, уже обрезанные до экрана; w, h > 0). Области, пришедшие до начала
 * обновления, объединяются. 4 gray: границы не используются, сравнивается весь кадр. 1 bit: обновляется окно.
 * Вместо частичного выполняется полное обновление, если режим панели не совпадает с запрошенным, на панели нет известной
 * картинки (первый кадр, после ошибки) или выбран лимит частичных подряд.
 */
void purrgo_eink_request_region(int16_t x, int16_t y, int16_t w, int16_t h);

/* Частичных обновлений подряд после последнего полного (диагностика, самотесты). */
uint8_t purrgo_eink_partial_count(void);

/* Одна строка в лог: сколько всего HAT спал и не спал, сколько раз просыпался, текущее состояние. */
void purrgo_eink_log_stats(void);

/* Продвинуть автомат. Не блокирует. Вызывать на каждом проходе главного цикла. */
void purrgo_eink_poll(void);

/*
 * Сколько мс МК может спать (Sleep, Stop 2), прежде чем purrgo_eink_poll() снова сможет продвинуть дело. Вызывать сразу
 * после purrgo_eink_poll().
 *   0                          опрос нужен сейчас (идёт отправка кадра по SPI, ожидание кончилось, есть запрос);
 *   PURRGO_EINK_WAIT_FOREVER   ждать нечего: HAT спит (или панель не инициализирована) и запросов нет;
 *   иначе                      наибольший срок сна; просыпаться раньше безвредно.
 * *on_busy (может быть NULL) = true: задание ждёт спада BUSY панели. Выводов с EXTI для BUSY в CubeMX пока нет, поэтому
 * вызывающий в этом случае будит МК сам, не реже чем раз в 100 мс.
 */
uint32_t purrgo_eink_wait_ms(bool *on_busy);

/* true, пока драйвер ещё может читать framebuffer. Рисовать в него можно, когда false (волна панели идёт без данных). */
bool purrgo_eink_data_busy(void);

/* true, пока есть невыполненный запрос или операция драйвера (init, кадр, выключение аналога). */
bool purrgo_eink_is_busy(void);

/* true, если последний запрос снят после PURRGO_EINK_MAX_FAILURES неудач подряд; сбрасывается новым запросом. */
bool purrgo_eink_failed(void);

/* Блокирующе дождаться окончания запрошенных обновлений (не дольше PURRGO_EINK_WAIT_LIMIT_MS). true - всё прошло. */
bool purrgo_eink_wait(void);

/*
 * Шаг 9.1.19: дисплей признан неисправным (purrgo/hw_health.h). Заказывает отключение: через EINK_DISABLE_GRACE_MS (дать ядру
 * заказать кадр с причиной) панель отключается, когда последний кадр прошёл и HAT заснул или когда последняя попытка не
 * удалась, но не позже 45 с. Отключённая панель не запускает обновлений, HAT спит до перезапуска прибора.
 */
void purrgo_eink_disable_on_fault(void);
bool purrgo_eink_is_disabled(void);

/*
 * Шаг 9.1.19: после аварийного сброса (boot_guard: останов) панель могла остаться с включённым аналогом. Возвращает линии HAT,
 * выключает аналог принудительно и усыпляет HAT. Блокирует. Вызывать до purrgo_eink_init().
 */
void purrgo_eink_hat_off_after_reset(void);

/*
 * Блокирующе: purrgo_eink_wait(), затем выключение аналога и сон HAT. Изображение на панели остаётся без питания.
 * Следующее обновление снова начнётся с init.
 */
void purrgo_eink_sleep(void);

#endif /* PURRGO_EINK_H */
