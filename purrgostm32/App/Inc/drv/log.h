/*
 * Отладочный лог в USART1 (PA9, TX, 115200 8N1).
 *
 * USART включается только на время вывода строки: purrgo_log() включает тактирование и вывод PA9, передаёт строку,
 * дожидается конца передачи и полностью выключает USART (HAL_UART_DeInit: тактирование отключено, PA9 и PA10 в
 * analog). Между сообщениями USART1 и PA9 тока не потребляют, подключённый USB-UART адаптер ничего не подпитывает
 * через вывод МК.
 *
 * Вызывать нельзя из прерываний: вывод блокирующий и опирается на HAL_GetTick().
 */
#ifndef PURRGO_LOG_H
#define PURRGO_LOG_H

#include <stdarg.h>
#include <stddef.h>

/*
 * printf-подобный вывод строки "[время мс] текст\r\n" (слишком длинная строка обрезается). Время - HAL_GetTick(),
 * то есть часы LPTIM1 на LSI: идут и в Stop 2.
 */
void purrgo_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* То же с va_list (шаг 9.1.3: на нём построен purrgo_logger_write() ядра, port/logger.c). */
void purrgo_log_v(const char *fmt, va_list ap) __attribute__((format(printf, 1, 0)));

/*
 * Копия каждой выведенной строки (с отметкой времени и "\r\n", без нуля на конце) для записи лога на SD, шаг 9.1.5
 * (port/logger.c). NULL - выключено. Получатель не должен выводить в лог из самого вызова.
 */
typedef void (*purrgo_log_sink_t)(const char *line, size_t len);
void purrgo_log_set_sink(purrgo_log_sink_t sink);

#endif /* PURRGO_LOG_H */
