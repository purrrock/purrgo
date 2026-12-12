/*
 * Шаг 9.1.11: счётчики файловой системы для профилировки кадра карты (fs_hal.c). Копятся всегда (несколько сложений на
 * операцию), читаются и сбрасываются purrgo_fs_stats_take(): один кадр - один вызов. Время - в мс по системным часам, на
 * коротких операциях это среднее по многим вызовам, а не точное значение каждой.
 */
#ifndef PURRGO_FS_STATS_H
#define PURRGO_FS_STATS_H

#include <stdint.h>

typedef struct
{
  uint32_t opens;          /* открыто файлов на чтение (с учётом построения CLMT) */
  uint32_t open_ms;        /* сколько мс на них ушло */
  uint32_t reads;          /* вызовов purrgo_fs_read() */
  uint32_t read_bytes;     /* отдано байт */
  uint32_t misses;         /* промахов кэша секторов: обращений к карте */
  uint32_t miss_sectors;   /* прочитано секторов с карты (read-ahead считается) */
  uint32_t miss_ms;        /* сколько мс на эти обращения */
} purrgo_fs_stats_t;

/* Забрать накопленное и начать счёт заново. out может быть NULL (только сброс). */
void purrgo_fs_stats_take(purrgo_fs_stats_t *out);

#endif /* PURRGO_FS_STATS_H */
