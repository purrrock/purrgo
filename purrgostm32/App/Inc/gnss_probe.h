/*
 * Шаг 4.4: приём NMEA от GNSS и определение типа старта (горячий/холодный). Диагностика для теста BBR.
 *
 * Модулю ничего не отправляется: после подачи VCC он работает с заводской настройкой (38400 бод, NMEA 1 Гц). LPUART1
 * только принимает (PA3), PA2 остаётся в Analog. Приём по прерыванию байт за байтом в кольцевой буфер, разбор строк
 * NMEA (с проверкой контрольной суммы) - из основного цикла в purrgo_gnss_probe_poll().
 *
 * Тип старта по времени до первого фикса от момента EN = High (порог PURRGO_STAGE4_HOT_MS, 15 с, как в старом тесте
 * GNSS_BBR, docs/gnss-retention.md) и по дате в первой строке RMC: 070321 - часы модуля сброшены (BBR потерян).
 * Время до фикса зависит и от неба (4-5 спутников: 7-11 с даже в горячем старте), поэтому дата и сырые строки в логе
 * главнее порога.
 *
 * LPUART1 создаётся CubeMX (hlpuart1, MX_LPUART1_UART_Init, обработчик LPUART1_IRQHandler), см. Plan.md, шаг 4.4.
 */
#ifndef PURRGO_GNSS_PROBE_H
#define PURRGO_GNSS_PROBE_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Шаг 7.2: -DPURRGO_STAGE7_GNSS_DMA=1 - приём LPUART1 -> LPDMA1 (круговой linked-list в SRAM4, буфер 2048 байт), вместо
 * приёма по прерыванию байт за байтом (шаг 4.4). Разбор NMEA и результат те же. Основной цикл забирает накопленное из
 * буфера в purrgo_gnss_probe_poll() (в окне будильник не реже раза в 250 мс). Канал LPDMA1 и LPUART1 включаются в
 * purrgo_gnss_probe_start() и выключаются в purrgo_gnss_probe_stop() (HAL_DMA_DeInit, тактирование LPDMA1 отключено).
 */
#ifndef PURRGO_STAGE7_GNSS_DMA
#define PURRGO_STAGE7_GNSS_DMA 0
#endif

/* Фикс не позже этого после EN = High считается горячим стартом, мс. */
#ifndef PURRGO_STAGE4_HOT_MS
#define PURRGO_STAGE4_HOT_MS 15000U
#endif

/* Значение времени в purrgo_gnss_probe_t, если событие не наступило. */
#define PURRGO_PROBE_NEVER 0xFFFFFFFFU

typedef struct
{
  uint32_t t_byte_ms;    /* первый принятый байт, мс от t0 */
  uint32_t t_nmea_ms;    /* первая строка NMEA с верной контрольной суммой */
  uint32_t t_date_ms;    /* первая RMC с непустой датой */
  uint32_t t_fix_ms;     /* первый фикс: RMC со статусом A или GGA с качеством > 0 */
  uint32_t bytes;        /* принято байт */
  uint32_t sentences;    /* строк с верной контрольной суммой */
  uint32_t bad_sum;      /* строк с неверной контрольной суммой */
  uint32_t rx_errors;    /* ошибки приёма (переполнение, шум, кадр) */
  uint32_t ring_lost;    /* байт потеряно из-за переполнения кольцевого буфера */
  uint8_t  sats;         /* спутников в решении по последней GGA */
  char     date[7];      /* дата из первой RMC, ddmmyy, или пустая строка */
  char     first_rmc[84];   /* первая RMC с верной суммой (без суммы), для проверки глазами */
  char     first_gga[84];   /* первая GGA */
} purrgo_gnss_probe_t;

/* Включить LPUART1 на приём и обнулить результат. t0_ms - момент EN = High (HAL_GetTick()). */
void purrgo_gnss_probe_start(uint32_t t0_ms);

/* Выключить LPUART1 (тактирование отключено, PA2/PA3 в Analog). Результат остаётся доступным. */
void purrgo_gnss_probe_stop(void);

/* Разобрать накопленные байты. Из основного цикла, часто (кольцевой буфер 512 байт - около 130 мс потока). */
void purrgo_gnss_probe_poll(void);

/* Результат текущего или последнего окна. */
const purrgo_gnss_probe_t *purrgo_gnss_probe_result(void);

/* true - результат содержит фикс. */
bool purrgo_gnss_probe_has_fix(void);

/*
 * Шаг 7.1: одна строка в лог: режимы PA2 (TX) и PA3 (RX), включено ли тактирование LPUART1 и LPDMA1, источник kernel clock
 * LPUART1 (CCIPR3.LPUART1SEL: 0 = PCLK3, правило 7). Ожидается: PA2=an PA3=an LPUART1EN=0 LPDMA1EN=0 LPUART1SEL=0.
 */
void purrgo_gnss_log_uart_state(void);

#endif /* PURRGO_GNSS_PROBE_H */
