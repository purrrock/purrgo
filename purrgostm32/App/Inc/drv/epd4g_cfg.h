/*
 * Настройки библиотеки epd4g (подключается через EPD4G_USER_CONFIG, CMakeLists.txt): сообщения библиотеки, в том
 * числе на каком шаге истёк таймаут BUSY, идут в лог.
 */
#ifndef PURRGO_EPD4G_CFG_H
#define PURRGO_EPD4G_CFG_H

#include "log.h"

#include "loadmon.h"

#define EPD4G_LOG(...) purrgo_log(__VA_ARGS__)

/* 1 - подробный лог дисплея: "E-Ink: HAT wake/sleep ..." (eink.c) и "[epd4g] init done". Ошибки и WARN идут всегда.
 * Нужен, пока проверяется сон HAT по логу; 0 - тише лог и меньше работы UART на каждый кадр. */
#ifndef PURRGO_EINK_VERBOSE
#define PURRGO_EINK_VERBOSE 1
#endif

#if !PURRGO_EINK_VERBOSE
#define EPD4G_LOG_INFO(...) ((void)0)
#endif

/* Профилировка загрузки (loadmon.h): упаковка кадра и SPI. Пустые макросы, если PURRGO_LOAD_PROFILE=0. */
#define EPD4G_PROF_PACK_BEGIN() purrgo_load_begin(PURRGO_LOAD_PACK)
#define EPD4G_PROF_PACK_END()   purrgo_load_end()
#define EPD4G_PROF_SPI_BEGIN()  purrgo_load_begin(PURRGO_LOAD_SPI)
#define EPD4G_PROF_SPI_END()    purrgo_load_end()

#endif /* PURRGO_EPD4G_CFG_H */
