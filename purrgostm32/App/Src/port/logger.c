/*
 * Логгер для ядра (purrgo/logger.h). Шаг 9.1.3: вывод - drv/log.c (USART1 включается на время строки). Шаг 9.1.5:
 * запись на SD (purrgo_logger_sd_*), перенесена из old-stm32-final:stm32/port/app/purrgo_logger.c.
 *
 * В файл идут все строки drv/log.c (и ядра, и драйверов), в том же виде, что в UART. Строки копятся в кольце и
 * пишутся пачками из purrgo_logger_sd_service(). Пока файл открыт, карта запитана: запись лога - отладочная функция,
 * по умолчанию выключена. Только сборка Debug (PURRGO_SD_LOG), в Release настройка SD LOG ничего не делает.
 *
 * Вызывать нельзя из прерываний: вывод блокирующий.
 */
#include "purrgo/logger.h"

#include "purrgo/fs_hal.h"
#include "purrgo/purrgo_format.h"
#include "purrgo/system_time.h"

#include "log.h"
#include "logger_port.h"

#include <stdarg.h>
#include <stddef.h>
#include <string.h>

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

#if PURRGO_SD_LOG

#define SD_LOG_DIR         "0:/PURRGO/LOGS"
#define SD_LOG_PATH        "0:/PURRGO/LOGS/LOG.TXT"
#define SD_LOG_OLD_PATH    "0:/PURRGO/LOGS/LOG.OLD"

#define SD_LOG_RING_SIZE   4096U        /* кольцо строк между вызовами сервиса */
#define SD_LOG_CHUNK       256U         /* порция записи в файл */
#define SD_LOG_FLUSH_MS    2000U        /* писать накопленное не реже раза в 2 с */
#define SD_LOG_FLUSH_FILL  (SD_LOG_RING_SIZE / 2U)   /* и раньше, если кольцо заполнено наполовину */
#define SD_LOG_SYNC_MS     10000U       /* f_sync не чаще раза в 10 с */
#define SD_LOG_RETRY_MS    5000U        /* повтор открытия, если карты нет или она не готова */
#define SD_LOG_MAX_BYTES   (2UL * 1024UL * 1024UL)   /* предел размера файла за сессию */

static bool s_enabled;              /* настройка (меню SD LOG), не факт открытия файла */
static bool s_stopped;              /* предел размера: до повторного включения */
static bool s_session;              /* LOG.TXT этой сессии уже создан: после сбоя карты дописываем */
static bool s_unsynced;
static bool s_in_service;           /* строки самого сервиса (ошибки ФС и SD) в кольцо не попадают */
static purrgo_file_t *s_file;
static uint32_t s_bytes;            /* записано за сессию */
static uint32_t s_retry_ms;
static uint32_t s_flush_ms;
static uint32_t s_sync_ms;

static char s_ring[SD_LOG_RING_SIZE];
static uint32_t s_head;
static uint32_t s_tail;
static uint32_t s_dropped;          /* строк потеряно из-за переполнения кольца */

static uint32_t ring_fill(void)
{
  return (s_head - s_tail) % SD_LOG_RING_SIZE;
}

/* Приёмник строк drv/log.c. Не помещается - строка отбрасывается целиком и учитывается. */
static void ring_push(const char *line, size_t len)
{
  if (!s_enabled || s_stopped || s_in_service)
  {
    return;
  }
  if (len > (size_t)((SD_LOG_RING_SIZE - 1U) - ring_fill()))
  {
    s_dropped++;
    return;
  }
  for (size_t i = 0U; i < len; i++)
  {
    s_ring[s_head] = line[i];
    s_head = (s_head + 1U) % SD_LOG_RING_SIZE;
  }
}

static uint32_t ring_pop(char *out, uint32_t size)
{
  uint32_t n = 0U;

  while ((n < size) && (s_tail != s_head))
  {
    out[n++] = s_ring[s_tail];
    s_tail = (s_tail + 1U) % SD_LOG_RING_SIZE;
  }
  return n;
}

static void close_file(void)
{
  if (s_file != NULL)
  {
    (void)purrgo_fs_close(s_file);
    s_file = NULL;
  }
  s_unsynced = false;
}

/* Закрыть после сбоя. permanent - до повторного включения; иначе повтор через SD_LOG_RETRY_MS с дозаписью. */
static void fail(const char *why, bool permanent, uint32_t now_ms)
{
  close_file();
  if (permanent)
  {
    s_stopped = true;
  }
  else
  {
    s_retry_ms = now_ms + SD_LOG_RETRY_MS;
  }
  purrgo_logger_write("SD LOG: %s (%s)", permanent ? "stopped" : "write failed, will retry", why);
}

static bool write_file(const char *data, uint32_t len)
{
  if (purrgo_fs_write(s_file, (const uint8_t *)data, len) != len)
  {
    return false;
  }
  s_bytes += len;
  s_unsynced = true;
  return true;
}

/* Всё накопленное в файл (с отметкой о потерянных строках). false - ошибка записи. */
static bool drain(void)
{
  char chunk[SD_LOG_CHUNK];
  uint32_t n;

  if (s_dropped != 0U)
  {
    const int m = purrgo_snprintf(chunk, sizeof chunk, "[SD LOG: %lu messages dropped]\r\n", (unsigned long)s_dropped);

    s_dropped = 0U;
    if ((m > 0) && !write_file(chunk, (uint32_t)m))
    {
      return false;
    }
  }
  while ((n = ring_pop(chunk, sizeof chunk)) != 0U)
  {
    if (!write_file(chunk, n))
    {
      return false;
    }
  }
  return true;
}

/* Открыть файл: LOG.TXT прошлого включения становится LOG.OLD. */
static void open_file(uint32_t now_ms)
{
  /* Тихая проверка: нет каталога - карты нет или она не готова. */
  if (!purrgo_fs_exists(SD_LOG_DIR))
  {
    s_retry_ms = now_ms + SD_LOG_RETRY_MS;
    return;
  }
  if (!s_session && purrgo_fs_exists(SD_LOG_PATH))
  {
    (void)purrgo_fs_replace(SD_LOG_PATH, SD_LOG_OLD_PATH);
  }
  s_file = purrgo_fs_open(SD_LOG_PATH, s_session ? FS_WRITE_APPEND : FS_WRITE_CREATE);
  if (s_file == NULL)
  {
    s_retry_ms = now_ms + SD_LOG_RETRY_MS;
    return;
  }

  char head[64];
  const int n = purrgo_snprintf(head, sizeof head, "=== PURRGO log, uptime %lu ms%s ===\r\n", (unsigned long)now_ms,
                                s_session ? ", card back" : "");

  s_session = true;
  s_flush_ms = now_ms;
  s_sync_ms = now_ms;
  if ((n > 0) && !write_file(head, (uint32_t)n))
  {
    fail("write error", false, now_ms);
  }
}

/* Дописать накопленное и строку trailer, sync, закрыть, отпустить карту. Без открытого файла накопленное теряется. */
static void finish(const char *trailer)
{
  s_in_service = true;
  if (s_file != NULL)
  {
    if (drain() && (trailer != NULL))
    {
      (void)write_file(trailer, (uint32_t)strlen(trailer));
    }
    (void)purrgo_fs_sync(s_file);
  }
  close_file();
  purrgo_fs_idle_hint();
  s_in_service = false;
  s_enabled = false;
  s_tail = s_head;
  purrgo_log_set_sink(NULL);
}

void purrgo_logger_sd_set_enabled(bool enabled)
{
  if (enabled == s_enabled)
  {
    return;
  }
  if (!enabled)
  {
    finish(NULL);
    purrgo_logger_write("SD LOG: disabled");
    return;
  }
  s_enabled = true;
  s_stopped = false;
  s_session = false;
  s_bytes = 0U;
  s_dropped = 0U;
  s_retry_ms = purrgo_system_time_ms();   /* открыть при первом же вызове сервиса */
  s_tail = s_head;
  purrgo_log_set_sink(ring_push);
  purrgo_logger_write("SD LOG: enabled");
}

void purrgo_logger_sd_shutdown(void)
{
  if (!s_enabled)
  {
    return;
  }

  char line[64];
  const int n = purrgo_snprintf(line, sizeof line, "=== PURRGO power off, uptime %lu ms ===\r\n",
                                (unsigned long)purrgo_system_time_ms());

  finish((n > 0) ? line : NULL);
}

bool purrgo_logger_sd_enabled(void)
{
  return s_enabled;
}

void purrgo_logger_sd_service(uint32_t now_ms)
{
  if (!s_enabled || s_stopped)
  {
    return;
  }
  s_in_service = true;

  if (s_file == NULL)
  {
    if ((int32_t)(now_ms - s_retry_ms) >= 0)
    {
      open_file(now_ms);
    }
    /* Пока карты нет, старое вытесняется: свежие строки важнее. */
    if ((s_file == NULL) && (ring_fill() > SD_LOG_FLUSH_FILL))
    {
      char drop[SD_LOG_CHUNK];

      (void)ring_pop(drop, sizeof drop);
    }
    s_in_service = false;
    return;
  }

  if (((uint32_t)(now_ms - s_flush_ms) >= SD_LOG_FLUSH_MS) || (ring_fill() >= SD_LOG_FLUSH_FILL))
  {
    s_flush_ms = now_ms;
    if (!drain())
    {
      fail("write error", false, now_ms);
    }
    else if (s_bytes >= SD_LOG_MAX_BYTES)
    {
      fail("size limit", true, now_ms);
    }
  }

  if ((s_file != NULL) && s_unsynced && ((uint32_t)(now_ms - s_sync_ms) >= SD_LOG_SYNC_MS))
  {
    s_sync_ms = now_ms;
    if (purrgo_fs_sync(s_file))
    {
      s_unsynced = false;
    }
    else
    {
      fail("sync error", false, now_ms);
    }
  }
  s_in_service = false;
}

/* Мс до момента at (0 - уже прошёл). */
static uint32_t until(uint32_t at, uint32_t now_ms)
{
  const int32_t rem = (int32_t)(at - now_ms);

  return (rem > 0) ? (uint32_t)rem : 0U;
}

uint32_t purrgo_logger_sd_next_ms(uint32_t now_ms)
{
  if (!s_enabled || s_stopped)
  {
    return UINT32_MAX;
  }
  if (s_file == NULL)
  {
    return until(s_retry_ms, now_ms);
  }

  /* Нечего писать - не будить ради записи (останется срок sync, если есть несинхронизированное). */
  uint32_t ms = (ring_fill() != 0U) ? until(s_flush_ms + SD_LOG_FLUSH_MS, now_ms) : UINT32_MAX;

  if (s_unsynced)
  {
    const uint32_t sync = until(s_sync_ms + SD_LOG_SYNC_MS, now_ms);

    ms = (sync < ms) ? sync : ms;
  }
  return ms;
}

#else /* !PURRGO_SD_LOG */

void purrgo_logger_sd_set_enabled(bool enabled)
{
  (void)enabled;
}

void purrgo_logger_sd_shutdown(void)
{
}

bool purrgo_logger_sd_enabled(void)
{
  return false;
}

void purrgo_logger_sd_service(uint32_t now_ms)
{
  (void)now_ms;
}

uint32_t purrgo_logger_sd_next_ms(uint32_t now_ms)
{
  (void)now_ms;
  return UINT32_MAX;
}

#endif /* PURRGO_SD_LOG */
