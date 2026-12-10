/*
 * Настройки библиотеки epd4g (подключается через EPD4G_USER_CONFIG, CMakeLists.txt): сообщения библиотеки, в том
 * числе на каком шаге истёк таймаут BUSY, идут в лог.
 */
#ifndef PURRGO_EPD4G_CFG_H
#define PURRGO_EPD4G_CFG_H

#include "log.h"

#define EPD4G_LOG(...) purrgo_log(__VA_ARGS__)

#endif /* PURRGO_EPD4G_CFG_H */
