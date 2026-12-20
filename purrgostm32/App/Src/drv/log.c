/*
 * Лог в USART1 с включением на время вывода. См. log.h.
 */
#include "log.h"
#include "loadmon.h"

#include "main.h"
#include "usart.h"

#include <stdarg.h>
#include <stdio.h>

#define LOG_LINE_MAX    128U
/* 128 символов при 115200 бод - около 11 мс; запас на тактирование 4 МГц и паузы. */
#define LOG_TX_TIMEOUT  100U

static purrgo_log_sink_t s_sink;

void purrgo_log_set_sink(purrgo_log_sink_t sink)
{
    s_sink = sink;
}

static void log_v_impl(const char *fmt, va_list ap)
{
    char line[LOG_LINE_MAX];

    int n = snprintf(line, sizeof line, "[%lu] ", (unsigned long)HAL_GetTick());
    if (n < 0)
    {
        return;
    }

    const int m = vsnprintf(line + n, sizeof line - (size_t)n, fmt, ap);
    if (m < 0)
    {
        return;
    }

    size_t len = (size_t)n + (size_t)m;
    if (len > sizeof line - 3U)
    {
        len = sizeof line - 3U;   /* обрезано: место под "\r\n" */
    }
    /* Сообщения ядра сами заканчиваются "\r\n" или "\n\r": без этого в логе были бы пустые строки. */
    while ((len > (size_t)n) && ((line[len - 1U] == '\r') || (line[len - 1U] == '\n')))
    {
        len--;
    }
    line[len++] = '\r';
    line[len++] = '\n';

    MX_USART1_UART_Init();   /* HAL_UART_Init + MspInit: тактирование USART1 и вывод PA9 */
    (void)HAL_UART_Transmit(&huart1, (const uint8_t *)line, (uint16_t)len, LOG_TX_TIMEOUT);   /* ждёт и TC */
    (void)HAL_UART_DeInit(&huart1);   /* тактирование отключено, PA9 и PA10 в analog */

    if (s_sink != NULL)
    {
        s_sink(line, len);
    }
}

void purrgo_log_v(const char *fmt, va_list ap)
{
    purrgo_load_begin(PURRGO_LOAD_LOG);   /* -DPURRGO_LOAD_PROFILE=1 (loadmon.h) */
    log_v_impl(fmt, ap);
    purrgo_load_end();
}

void purrgo_log(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    purrgo_log_v(fmt, ap);
    va_end(ap);
}
