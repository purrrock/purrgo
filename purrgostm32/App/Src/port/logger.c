/*
 * Шаг 9.1.3: логгер для ядра (purrgo/logger.h). Вывод - drv/log.c (USART1 включается на время строки).
 *
 * Запись на SD (purrgo_logger_sd_*) пока заглушка: настройка запоминается, файл не пишется. Настоящая запись
 * (кольцо, LOG.TXT / LOG.OLD, sync по таймеру) приходит вместе с записью на SD, шаг 9.1.5.
 *
 * Вызывать нельзя из прерываний: вывод блокирующий.
 */
#include "purrgo/logger.h"

#include "log.h"

#include <stdarg.h>

static bool s_sd_enabled;   /* настройка (меню SD LOG), не факт открытия файла */

void purrgo_logger_init(void)
{
}

void purrgo_logger_write(const char *format, ...)
{
  va_list ap;

  va_start(ap, format);
  purrgo_log_v(format, ap);
  va_end(ap);
}

void purrgo_logger_sd_set_enabled(bool enabled)
{
  if (enabled && !s_sd_enabled)
  {
    PURRGO_LOGW("SD log: not implemented yet, nothing is written");
  }
  s_sd_enabled = enabled;
}

void purrgo_logger_sd_shutdown(void)
{
}

bool purrgo_logger_sd_enabled(void)
{
  return s_sd_enabled;
}

void purrgo_logger_sd_service(uint32_t now_ms)
{
  (void)now_ms;
}
