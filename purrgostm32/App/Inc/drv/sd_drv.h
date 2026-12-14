/*
 * microSD по SPI2 с питанием через ключ MT9700-N (SD_PWR, PA4). Этап 5 плана (Plan.md).
 *
 * Питание и линии (правила перенесены из старого проекта, docs/hardware.md, «Питание карты»):
 *   - в выключенном состоянии ключ выключен (PA4 Low), SCK (PB13) и MOSI (PB15) выходами в Low, MISO (PB14), CS (PB12) и
 *     Detect_SD (PB10) в Analog (Hi-Z): ни одна линия не подаёт High в обесточенную карту (иначе она запитывается через
 *     защитные диоды и подтяжки модуля, а PB10 с подтяжкой давал ~1,9 В на выходе ключа);
 *   - включение: пауза PURRGO_SD_POWER_OFF_MIN_MS с момента снятия питания, ключ, пауза PURRGO_SD_POWER_RAMP_MS, линии в
 *     состояние покоя как в старом проекте (CS = High, MOSI = High, SCK = Low выходами, MISO Analog, Detect_SD вход с
 *     подтяжкой), SPI2 не быстрее 400 кГц (делитель от PCLK1), sd_spi_init() (74 такта, CMD0, CMD8, ACMD41, CMD58, CMD16), затем не быстрее 20 МГц (на MSIS - 2 МГц);
 *   - выключение: sd_spi_sync() (дождаться конца записи внутри карты), SPI2 DeInit, парковка линий (SCK и MOSI в Low,
 *     MISO, CS и Detect_SD в Analog), только потом ключ (PA4 Low).
 * Подавление dead-battery подтяжек UCPD на PB15 (шаг 5.3) не делается: на ток простоя не влияет (Plan.md).
 *
 * Блокирующие функции (HAL_Delay), вызывать из основного цикла. Нужна таймбаза (HAL_GetTick(), timebase.h). Диск FatFs
 * (disk_*) один, pdrv = 0, привязан к этому модулю. SPI2 тактируется только от PCLK1 (правило 7, Plan.md).
 */
#ifndef PURRGO_SD_DRV_H
#define PURRGO_SD_DRV_H

#include <stdbool.h>
#include <stdint.h>

/* Пауза без питания перед повторным включением, мс: карта должна разрядиться ниже 0,5 В (SD Physical Layer Spec). */
#ifndef PURRGO_SD_POWER_OFF_MIN_MS
#define PURRGO_SD_POWER_OFF_MIN_MS 250U
#endif

/* Пауза после включения ключа до первого такта, мс: нарастание напряжения (<= 35 мс по спецификации) и запуск карты. */
#ifndef PURRGO_SD_POWER_RAMP_MS
#define PURRGO_SD_POWER_RAMP_MS 10U
#endif

/*
 * Шаг 5.2: 1 - один раз при старте включить карту, смонтировать FatFs, прочитать и перезаписать файл 0:/PG_STEP52.TXT,
 * выключить карту (sd_selftest.c). По умолчанию 0: кода нет, прошивка как на 5.1.
 * Сборка: cmake --preset Release -DCMAKE_C_FLAGS=-DPURRGO_STAGE5_SD_TEST=1
 */
#ifndef PURRGO_STAGE5_SD_TEST
#define PURRGO_STAGE5_SD_TEST 0
#endif

/* 1 - обмен напрямую через регистры SPI2 (алгоритм старого проекта, xfer_fast), 0 - через HAL_SPI_TransmitReceive. */
#ifndef PURRGO_SD_SPI_FAST_XFER
#define PURRGO_SD_SPI_FAST_XFER 1
#endif

/*
 * Полярность Detect_SD (PB10): 1 - карта вставлена при High (как в старом проекте), 0 - при Low, 2 - вывода нет (карта
 * считается вставленной всегда). Нужна, чтобы отличить отказ карты от отсутствия карты (hw_health.h: без карты отказа нет).
 */
#ifndef PURRGO_SD_DETECT_ACTIVE_HIGH
#define PURRGO_SD_DETECT_ACTIVE_HIGH 1
#endif

/* Принять, что карта сейчас обесточена (состояние после сброса), и запомнить этот момент для паузы перед включением. */
void purrgo_sd_init(void);

/*
 * Включить карту и инициализировать её в SPI-режиме. true - карта готова к обмену (диск FatFs доступен).
 * false - карта не ответила: питание уже снято. Повторный вызов при включённой карте ничего не делает (true).
 */
bool purrgo_sd_power_on(void);

/*
 * Карта по Detect_SD на месте? Пока карта под питанием - уровень сейчас, иначе - уровень на последней попытке включения
 * (purrgo_sd_power_on()). Нужна после неудачного включения или ошибки обмена: false - карты нет, это не отказ.
 */
bool purrgo_sd_card_seen(void);

/* Выключить карту (порядок в шапке). Безопасно вызывать в любом состоянии. Файлы FatFs к этому моменту закрыть и ФС размонтировать. */
void purrgo_sd_power_off(void);

/* Частота шин сменилась (clock.c): включённый SPI2 получает новый делитель. */
void purrgo_sd_clock_changed(void);

/* true - карта включена и инициализирована. */
bool purrgo_sd_is_on(void);

/* Уровень Detect_SD (PB10): 1/0, -1 - карта выключена (вывод в Analog, читать нечего). Вход с подтяжкой включается на 1 мс. */
int purrgo_sd_detect_level(void);

/* Одна строка в лог: режимы и уровни PA4, PB10, PB12..PB15 по регистрам (контроль безопасных состояний, правило 6). */
void purrgo_sd_log_pins(void);

#if PURRGO_STAGE5_SD_TEST
/* Шаг 5.2: цикл включение - монтирование - чтение/запись файла - выключение, результат и времена в лог. */
void purrgo_sd_selftest(void);
#endif

#endif /* PURRGO_SD_DRV_H */
