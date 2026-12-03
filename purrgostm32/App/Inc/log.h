/*
 * Отладочный лог в USART1 (PA9, TX, 115200 8N1).
 *
 * USART включается только на время вывода строки: purrgo_log() включает тактирование и вывод PA9, передаёт
 * строку, дожидается конца передачи и полностью выключает USART (HAL_UART_DeInit: тактирование отключено,
 * PA9 в analog). Между сообщениями USART1 и PA9 тока не потребляют, подключённый USB-UART адаптер тоже ничего
 * не подпитывает через вывод МК.
 *
 * Вызывать нельзя из прерываний (вывод блокирующий, нужен HAL_GetTick()).
 */
#ifndef PURRGO_LOG_H
#define PURRGO_LOG_H

#include <stdint.h>

/* Привести USART1 в выключенное состояние (на случай, если CubeMX вызвал MX_USART1_UART_Init() сам). */
void purrgo_log_init(void);

/*
 * printf-подобный вывод строки "[время мс] текст\r\n" (слишком длинная строка обрезается). Время - HAL_GetTick(),
 * то есть LSI-часы LPTIM1: идёт и в Stop 2.
 */
void purrgo_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#endif /* PURRGO_LOG_H */
