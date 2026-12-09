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

/*
 * Шаг 7.2b: -DPURRGO_STAGE7_GNSS_TX=1 (только вместе с PURRGO_STAGE7_GNSS_DMA=1) - передача модулю по LPUART1 TX (PA2)
 * на заводской скорости 38400 и разбор кадров UBX в том же потоке, что и NMEA. Модуль настраивается в слое RAM (после
 * EN = Low пропадает, BBR и Flash не трогаем). Через PURRGO_STAGE7_TX_FIRST_MS после первой строки NMEA уходит опрос
 * MON-VER, через PURRGO_STAGE7_TX_GAP_MS после него - VALSET CFG-MSGOUT-UBX_NAV_PVT_UART1 = 1; в итоге окна: ACK/NAK,
 * версия модуля, число принятых кадров UBX и NAV-PVT (тип фикса и число спутников).
 */
#ifndef PURRGO_STAGE7_GNSS_TX
#define PURRGO_STAGE7_GNSS_TX 0
#endif
#if (PURRGO_STAGE7_GNSS_TX) && !(PURRGO_STAGE7_GNSS_DMA)
#error "PURRGO_STAGE7_GNSS_TX needs PURRGO_STAGE7_GNSS_DMA=1"
#endif
#ifndef PURRGO_STAGE7_TX_FIRST_MS
#define PURRGO_STAGE7_TX_FIRST_MS 300U
#endif
#ifndef PURRGO_STAGE7_TX_GAP_MS
#define PURRGO_STAGE7_TX_GAP_MS 1000U
#endif

/*
 * Шаг 7.3: -DPURRGO_STAGE7_GNSS_STOP=1 (только с PURRGO_STAGE7_GNSS_DMA=1) - в окне приёма МК спит в Stop 2, а не в
 * Sleep. Приём идёт без ядра: LPUART1 (kernel clock HSI16, запрашивается самим LPUART1 по старт-биту), LPDMA1 и SRAM4
 * в автономном режиме (RCC_SRDAMR). Источник LPUART1SEL переключается на HSI16 только на время окна и возвращается в
 * PCLK3 в purrgo_gnss_probe_stop() (правило 7 Plan.md: HSI16 в мультиплексоре держит ток и вне окна). Пробуждение:
 * будильник LPTIM1 (PURRGO_STAGE7_STOP_WAKE_MS) и половина/весь буфер LPDMA1 (запас). Скорость UART остаётся 38400.
 *
 * -DPURRGO_STAGE7_STOP_RXNE=1 - вариант для сравнения: дополнительно будить прерыванием RXNE LPUART1 по первому байту
 * (разрешается только на время сна, под PRIMASK) и после пробуждения оставаться в Sleep, пока в буфер не перестанут
 * поступать байты (PURRGO_STAGE7_STOP_QUIET_MS), как в старом проекте. Без него (по умолчанию) МК просыпается только
 * по будильнику и забирает накопленное из буфера: пачка эпохи (260 мс на 38400 бод) проходит без участия ядра.
 *
 * -DPURRGO_STAGE7_HSI_KERNEL_ON=1 - запасной вариант, если в Stop 2 теряется первый байт: HSIKERON = 1 на время окна.
 */
#ifndef PURRGO_STAGE7_GNSS_STOP
#define PURRGO_STAGE7_GNSS_STOP 0
#endif
#if (PURRGO_STAGE7_GNSS_STOP) && !(PURRGO_STAGE7_GNSS_DMA)
#error "PURRGO_STAGE7_GNSS_STOP needs PURRGO_STAGE7_GNSS_DMA=1"
#endif
#ifndef PURRGO_STAGE7_STOP_RXNE
#define PURRGO_STAGE7_STOP_RXNE 0
#endif
#ifndef PURRGO_STAGE7_HSI_KERNEL_ON
#define PURRGO_STAGE7_HSI_KERNEL_ON 0
#endif
/* Период будильника во сне в окне, мс. Буфер 2048 байт при ~1000 байт/с заполняется за 2 с: не больше 1000. */
#ifndef PURRGO_STAGE7_STOP_WAKE_MS
#define PURRGO_STAGE7_STOP_WAKE_MS 250U
#endif
#if (PURRGO_STAGE7_STOP_WAKE_MS) < 1 || (PURRGO_STAGE7_STOP_WAKE_MS) > 1000
#error "PURRGO_STAGE7_STOP_WAKE_MS must be 1..1000"
#endif
/* Тишина на входе, после которой можно в Stop 2 (только с PURRGO_STAGE7_STOP_RXNE), мс. */
#ifndef PURRGO_STAGE7_STOP_QUIET_MS
#define PURRGO_STAGE7_STOP_QUIET_MS 15U
#endif

/*
 * Шаг 7.5: -DPURRGO_STAGE7_GNSS_MSGSET=1 (только с PURRGO_STAGE7_GNSS_TX=1) - после VALSET NAV-PVT тем же способом (слой
 * RAM, по одному ключу, через PURRGO_STAGE7_MSGSET_GAP_MS) уходит CFG-UART1OUTPROT-NMEA = 0: NMEA на UART1 выключается
 * совсем, остаётся поток UBX. Фикс, число спутников и дата для окна (fix+hold, HOT/COLD) берутся из NAV-PVT (раньше из
 * NMEA). -DPURRGO_STAGE7_MSGSET_SAT=1 - дополнительно NAV-SAT (ключ CFG-MSGOUT-UBX_NAV_SAT_UART1 = 1), чтобы увидеть цену
 * этого сообщения в потоке (~260 байт при 20 спутниках).
 */
#ifndef PURRGO_STAGE7_GNSS_MSGSET
#define PURRGO_STAGE7_GNSS_MSGSET 0
#endif
#if (PURRGO_STAGE7_GNSS_MSGSET) && !(PURRGO_STAGE7_GNSS_TX)
#error "PURRGO_STAGE7_GNSS_MSGSET needs PURRGO_STAGE7_GNSS_TX=1"
#endif
#ifndef PURRGO_STAGE7_MSGSET_SAT
#define PURRGO_STAGE7_MSGSET_SAT 0
#endif
#ifndef PURRGO_STAGE7_MSGSET_GAP_MS
#define PURRGO_STAGE7_MSGSET_GAP_MS 500U
#endif
/*
 * Шаг 7.6: -DPURRGO_STAGE7_GNSS_BBR=1 (только с PURRGO_STAGE7_GNSS_MSGSET=1) - конфигурация (NAV-PVT, NMEA off, по флагу
 * NAV-SAT) пишется в слои RAM и BBR (layers = 0x03). В первом окне она отправляется как на 7.5. В следующих окнах ничего не
 * отправляется: если сразу идут кадры UBX без единой строки NMEA, значит BBR модуля пережил снятие VCC ключом (cfg_mode =
 * KEPT). Если пошёл NMEA (BBR потерян: резервное питание модуля, аппаратный сброс) или нет NAV-PVT за
 * PURRGO_STAGE7_BBR_WAIT_MS, конфигурация отправляется заново (cfg_mode = RESENT).
 */
#ifndef PURRGO_STAGE7_GNSS_BBR
#define PURRGO_STAGE7_GNSS_BBR 0
#endif
#if (PURRGO_STAGE7_GNSS_BBR) && !(PURRGO_STAGE7_GNSS_MSGSET)
#error "PURRGO_STAGE7_GNSS_BBR needs PURRGO_STAGE7_GNSS_MSGSET=1"
#endif
#ifndef PURRGO_STAGE7_BBR_WAIT_MS
#define PURRGO_STAGE7_BBR_WAIT_MS 4000U
#endif
#define PURRGO_CFG_SENT   0U   /* конфигурация отправлена в этом окне */
#define PURRGO_CFG_KEPT   1U   /* не отправлялась: BBR модуля её сохранил */
#define PURRGO_CFG_RESENT 2U   /* ожидали BBR, не подтвердился, отправлена заново */

/*
 * Шаг 7.7: -DPURRGO_STAGE7_GNSS_PSM=1 (только с PURRGO_STAGE7_GNSS_MSGSET=1) - приёмник в PSMCT (циклическое слежение,
 * CFG-PM-OPERATEMODE = 2). Как в /stm32: после сообщений уходят CFG-SIGNAL-SBAS_ENA = 0 и CFG-SIGNAL-BDS_B1C_ENA = 0
 * (в PSM эти сигналы не поддерживаются; слои как у остальной конфигурации, с BBR_ключом - RAM и BBR), затем
 * CFG-PM-DONOTENTEROFF = 1 и CFG-PM-OPERATEMODE = 2 - только в слой RAM (в BBR приёмник PSMCT отклоняет, а после снятия
 * VCC RAM пуста, то есть полная мощность). Поэтому эти два ключа уходят в каждом окне, в том числе в окне KEPT
 * (шаг 7.6): постоянная часть конфигурации остаётся в BBR, изменяемая отправляется заново. Период решений PSMCT
 * задаёт CFG-RATE-MEAS (заводские 1 с). В итоге окна: распределение psmState из NAV-PVT (4 - слежение с экономией).
 */
#ifndef PURRGO_STAGE7_GNSS_PSM
#define PURRGO_STAGE7_GNSS_PSM 0
#endif
#if (PURRGO_STAGE7_GNSS_PSM) && !(PURRGO_STAGE7_GNSS_MSGSET)
#error "PURRGO_STAGE7_GNSS_PSM needs PURRGO_STAGE7_GNSS_MSGSET=1"
#endif
/* Сколько кадров передаётся модулю за окно: MON-VER, NAV-PVT и по флагам NMEA off, NAV-SAT, 4 кадра PSM. */
#define PURRGO_PROBE_TX_STEPS \
  (2U + (PURRGO_STAGE7_GNSS_MSGSET ? (1U + (PURRGO_STAGE7_MSGSET_SAT ? 1U : 0U)) : 0U) + (PURRGO_STAGE7_GNSS_PSM ? 4U : 0U))
/* Первый кадр, который уходит в каждом окне (в том числе KEPT): ключи PSM, только в RAM. */
#define PURRGO_PROBE_TX_VOLATILE_FIRST (PURRGO_PROBE_TX_STEPS - (PURRGO_STAGE7_GNSS_PSM ? 2U : 0U))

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
  /* Шаг 7.2b (при PURRGO_STAGE7_GNSS_TX = 0 не заполняется). */
  uint32_t ubx_frames;   /* кадров UBX с верной суммой */
  uint32_t ubx_bad;      /* кадров UBX с неверной суммой */
  uint32_t ack;          /* UBX-ACK-ACK */
  uint32_t nak;          /* UBX-ACK-NAK */
  uint32_t pvt;          /* UBX-NAV-PVT */
  uint32_t t_pvt_ms;     /* первый NAV-PVT, мс от t0 */
  /* Шаг 7.2c: время до фикса по NAV-PVT (PURRGO_PROBE_NEVER - не наступило). Времена - момент разбора в poll(), то есть
   * с шагом до 250 мс (будильник окна), как и t_fix_ms по NMEA: сравнивать их между собой можно. */
  uint32_t t_pvt_time_ms;  /* первый PVT с valid: дата и время верны (UBX_PVT_VALID_DATE | UBX_PVT_VALID_TIME) */
  uint32_t t_pvt_fix_ms;   /* первый PVT с gnssFixOK и fixType >= 2 (2D или лучше) */
  uint32_t t_pvt_3d_ms;    /* первый PVT с gnssFixOK и fixType >= 3 */
  uint32_t hacc_first_mm;  /* hAcc в кадре, давшем t_pvt_3d_ms (0xFFFFFFFF - 3D не было) */
  uint32_t hacc_last_mm;   /* hAcc последнего PVT */
  uint16_t pdop_last;      /* PDOP * 100 последнего PVT */
  uint8_t  pvt_valid;      /* valid последнего PVT */
  /* Шаг 7.3 (без PURRGO_STAGE7_GNSS_STOP не заполняется). */
  uint32_t stop_entries;   /* сколько раз вошли в Stop 2 */
  uint32_t sleep_entries;  /* сколько раз вместо Stop 2 спали в Sleep (в буфере были данные, ошибка, не было тишины) */
  uint32_t dma_ht;         /* прерываний LPDMA1 по половине буфера */
  uint32_t dma_tc;         /* прерываний LPDMA1 по заполнению буфера */
  /* Шаг 7.5 (без PURRGO_STAGE7_GNSS_MSGSET не заполняется). */
  uint8_t  cfg_mode;         /* PURRGO_CFG_*  (шаг 7.6) */
  uint16_t psm_cnt[8];       /* решений NAV-PVT по psmState (flags bit 2..4), шаг 7.7 */
  uint32_t t_last_ms;        /* момент последнего poll(), мс от t0: конец окна */
  uint32_t t_nmea_last_ms;   /* последняя строка NMEA с верной суммой, мс от t0 */
  uint32_t t_msgset_ms;      /* когда отправлен CFG-UART1OUTPROT-NMEA = 0 (PURRGO_PROBE_NEVER - не отправлялся) */
  uint32_t bytes_at_msgset;  /* принято байт к этому моменту */
  uint32_t t_tx_ms[PURRGO_PROBE_TX_STEPS];   /* когда отправлены MON-VER и VALSET, мс от t0 (PURRGO_PROBE_NEVER - не отправлялся) */
  uint8_t  tx_sent;      /* сколько кадров отправлено */
  uint8_t  tx_fail;      /* сколько отправок не удалось */
  /* Шаг 7.8b: ключи PSM, отправленные в идущем окне (purrgo_gnss_probe_enter_psm). */
  uint8_t  psm_tx_sent;  /* сколько ключей PSM отправлено */
  uint8_t  psm_tx_fail;  /* сколько отправок не удалось */
  uint32_t t_psm_ms;     /* когда отправлен первый ключ PSM, мс от t0 (PURRGO_PROBE_NEVER - не отправлялся) */
  uint8_t  last_ack_cls; /* последний ответ ACK/NAK: класс и номер подтверждаемого кадра */
  uint8_t  last_ack_id;
  bool     last_ack_nak;
  uint8_t  pvt_fix;      /* NAV-PVT fixType последнего кадра */
  uint8_t  pvt_flags;    /* NAV-PVT flags (бит 0 - gnssFixOK) */
  uint8_t  pvt_sv;       /* NAV-PVT numSV */
  char     ver_sw[31];   /* MON-VER swVersion */
  char     ver_ext[6][31]; /* MON-VER, первые расширения */
  uint8_t  sats;         /* спутников в решении по последней GGA */
  char     date[7];      /* дата из первой RMC, ddmmyy, или пустая строка */
  char     first_rmc[84];   /* первая RMC с верной суммой (без суммы), для проверки глазами */
  char     last_rmc[84];    /* последняя RMC (шаг 7.2c: первая обычно без фикса и с этим сравнивается) */
  char     first_gga[84];   /* первая GGA */
} purrgo_gnss_probe_t;

/* Включить LPUART1 на приём и обнулить результат. t0_ms - момент EN = High (HAL_GetTick()). */
void purrgo_gnss_probe_start(uint32_t t0_ms);

/* Выключить LPUART1 (тактирование отключено, PA2/PA3 в Analog). Результат остаётся доступным. */
void purrgo_gnss_probe_stop(void);

/* Разобрать накопленные байты. Из основного цикла, часто (кольцевой буфер 512 байт - около 130 мс потока). */
void purrgo_gnss_probe_poll(void);

#if PURRGO_STAGE7_GNSS_STOP
/* Из главного цикла на каждом проходе после poll(): true - можно в Stop 2 (приём идёт без ошибки; при STOP_RXNE ещё и
 * буфер вычитан и тишина не меньше PURRGO_STAGE7_STOP_QUIET_MS). Запоминает результат для purrgo_gnss_probe_stop_arm(). */
bool purrgo_gnss_probe_stop_ready(uint32_t now_ms);
/* Перед входом в Stop 2, PRIMASK взведён. false - приём в ошибке или не идёт: спать в Sleep. */
bool purrgo_gnss_probe_stop_arm(void);
/* После сна, PRIMASK взведён: снять пробуждение по RXNE (если разрешено). */
void purrgo_gnss_probe_stop_disarm(void);
#endif

#if PURRGO_STAGE7_GNSS_TX
/*
 * Шаг 7.8b: перевести приёмник в PSMCT в уже идущем окне. Ключи уходят по одному из purrgo_gnss_probe_poll() с паузой
 * PURRGO_STAGE7_MSGSET_GAP_MS, после того как закончена обычная отправка окна: CFG-SIGNAL-SBAS_ENA = 0,
 * CFG-SIGNAL-BDS_B1C_ENA = 0 (в PSM не поддерживаются), CFG-PM-DONOTENTEROFF = 1, CFG-PM-OPERATEMODE = 2. Все четыре
 * только в слой RAM: после снятия VCC они пропадают вместе с питанием, BBR (NAV-PVT, NMEA off) остаётся прежним и
 * следующие обычные окна идут с полной мощностью и всеми сигналами. Не блокирует. Запрос сбрасывается началом окна.
 */
void purrgo_gnss_probe_enter_psm(void);
#endif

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
