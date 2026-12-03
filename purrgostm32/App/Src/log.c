/*
 * Лог в USART1 с включением на время вывода. См. log.h.
 */
#include "log.h"

#include "main.h"
#include "usart.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define LOG_LINE_MAX    128U
/* 128 символов при 115200 бод - около 11 мс; запас на тактирование 4 МГц и паузы. */
#define LOG_TX_TIMEOUT  100U

static void usart_off(void)
{
    (void)HAL_UART_DeInit(&huart1);   /* HAL_UART_MspDeInit: тактирование USART1 выключено, PA9/PA10 в analog */
}

void purrgo_log_init(void)
{
    usart_off();
}

void purrgo_log(const char *fmt, ...)
{
    char line[LOG_LINE_MAX];

    int n = snprintf(line, sizeof line, "[%lu] ", (unsigned long)HAL_GetTick());
    if (n < 0)
    {
        return;
    }

    va_list ap;
    va_start(ap, fmt);
    const int m = vsnprintf(line + n, sizeof line - (size_t)n, fmt, ap);
    va_end(ap);
    if (m < 0)
    {
        return;
    }

    size_t len = (size_t)n + (size_t)m;
    if (len > sizeof line - 3U)
    {
        len = sizeof line - 3U;   /* обрезано: место под "\r\n" */
    }
    line[len++] = '\r';
    line[len++] = '\n';

    MX_USART1_UART_Init();   /* HAL_UART_Init + MspInit: тактирование и вывод PA9 */
    (void)HAL_UART_Transmit(&huart1, (const uint8_t *)line, (uint16_t)len, LOG_TX_TIMEOUT);   /* ждёт и TC */
    usart_off();
}
