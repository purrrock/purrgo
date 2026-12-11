/*
 * Платформенная часть логгера, которой нет в purrgo/logger.h: нужна расчёту пробуждения в главном цикле.
 */
#ifndef PURRGO_LOGGER_PORT_H
#define PURRGO_LOGGER_PORT_H

#include <stdint.h>

/* 1 - запись лога на SD есть в прошивке (CMake: только Debug), 0 - purrgo_logger_sd_*() пустые. */
#ifndef PURRGO_SD_LOG
#define PURRGO_SD_LOG 1
#endif

/* Через сколько мс нужен purrgo_logger_sd_service(); UINT32_MAX - запись на SD выключена. */
uint32_t purrgo_logger_sd_next_ms(uint32_t now_ms);

#endif /* PURRGO_LOGGER_PORT_H */
