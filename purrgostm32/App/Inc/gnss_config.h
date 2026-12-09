/*
 * Флаги сборки GNSS и их значения по умолчанию (единственное место, где они задаются).
 *
 * Шаг 7.8b: всё, что отлажено на шагах 7.2-7.7 (приём LPUART1 -> LPDMA1, передача модулю, сон в Stop 2 в окне, набор
 * сообщений NAV-PVT без NMEA, конфигурация в BBR), включается одним флагом автомата окон:
 *   -DPURRGO_STAGE7_GNSS_DUTY=1                      - автомат окон gnss_duty (7.8a), без непрерывного режима;
 *   -DPURRGO_STAGE7_GNSS_DUTY=1 -DPURRGO_STAGE7_GNSS_CONT=1 - то же и непрерывный режим PSMCT (7.8b).
 * Отдельные флаги остаются для регрессии и сравнения: явно заданное значение (в том числе 0) сильнее умолчания.
 * Без DUTY умолчания нулевые, и сборка остаётся такой же, как на шагах 4.3-7.7 (прежние команды сборки в
 * Curr_measure.txt работают как раньше).
 */
#ifndef PURRGO_GNSS_CONFIG_H
#define PURRGO_GNSS_CONFIG_H

/* Шаг 7.8: автомат окон gnss_duty вместо фиксированных PURRGO_STAGE4_GNSS_ON_S / _OFF_S / _HOLD_S. */
#ifndef PURRGO_STAGE7_GNSS_DUTY
#define PURRGO_STAGE7_GNSS_DUTY 0
#endif
/* Шаг 7.8b: непрерывный режим PSMCT при слабом небе (только с DUTY). */
#ifndef PURRGO_STAGE7_GNSS_CONT
#define PURRGO_STAGE7_GNSS_CONT 0
#endif

/* Составные части цикла: по умолчанию включены вместе с DUTY. */
#ifndef PURRGO_STAGE4_GNSS_RX      /* 4.4: приём и разбор потока модуля в окне */
#define PURRGO_STAGE4_GNSS_RX (PURRGO_STAGE7_GNSS_DUTY)
#endif
#ifndef PURRGO_STAGE7_GNSS_DMA     /* 7.2: приём LPUART1 -> LPDMA1 */
#define PURRGO_STAGE7_GNSS_DMA (PURRGO_STAGE7_GNSS_DUTY)
#endif
#ifndef PURRGO_STAGE7_GNSS_TX      /* 7.2b: передача модулю (UBX) */
#define PURRGO_STAGE7_GNSS_TX (PURRGO_STAGE7_GNSS_DUTY)
#endif
#ifndef PURRGO_STAGE7_GNSS_STOP    /* 7.3: в окне МК спит в Stop 2 */
#define PURRGO_STAGE7_GNSS_STOP (PURRGO_STAGE7_GNSS_DUTY)
#endif
#ifndef PURRGO_STAGE7_GNSS_MSGSET  /* 7.5: NAV-PVT вместо NMEA */
#define PURRGO_STAGE7_GNSS_MSGSET (PURRGO_STAGE7_GNSS_DUTY)
#endif
#ifndef PURRGO_STAGE7_GNSS_BBR     /* 7.6: конфигурация в BBR модуля */
#define PURRGO_STAGE7_GNSS_BBR (PURRGO_STAGE7_GNSS_DUTY)
#endif

#endif /* PURRGO_GNSS_CONFIG_H */
