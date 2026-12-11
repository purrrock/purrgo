/*
 * Шаги 9.1.4 и 9.1.5: проверка файловой системы ядра. См. fs_selftest.h.
 */
#include "fs_selftest.h"

#if PURRGO_STAGE9_FS_TEST

#include "purrgo/config.h"
#include "purrgo/fs_hal.h"
#include "purrgo/logger.h"
#include "purrgo/purrgo_format.h"

#include "clock.h"
#include "fs_port.h"
#include "log.h"
#include "main.h"
#include "sd_drv.h"

#include <string.h>

#define CFG_MAX   512U
#define READ_BLK  4096U
#define READ_TOTAL (64U * 1024U)

static uint8_t s_buf[READ_BLK];

static void test_config(void)
{
  uint8_t whole[CFG_MAX];
  uint8_t tail[32];
  uint32_t size = 0U;
  const char *path = purrgo_fs_get_config_path();
  purrgo_file_t *f = purrgo_fs_open(path, FS_READ);

  if (f == NULL)
  {
    purrgo_log("FS test: %s: open FAILED (no config?)", path);
    return;
  }
  if (!purrgo_fs_size(f, &size))
  {
    purrgo_log("FS test: size FAILED");
  }
  const uint32_t n = purrgo_fs_read(f, whole, (size < CFG_MAX) ? size : CFG_MAX);
  uint32_t line = 0U;

  while ((line < n) && (whole[line] != '\r') && (whole[line] != '\n'))
  {
    line++;
  }
  purrgo_log("FS test: config size=%lu read=%lu first line: \"%.*s\"", (unsigned long)size, (unsigned long)n,
             (int)((line < 60U) ? line : 60U), (const char *)whole);

  /* Перемотка: хвост, прочитанный с seek, совпадает с хвостом, прочитанным подряд. */
  if ((n >= sizeof tail) && (n == size))
  {
    const uint32_t off = n - (uint32_t)sizeof tail;
    const bool s = purrgo_fs_seek(f, off);
    const uint32_t m = purrgo_fs_read(f, tail, (uint32_t)sizeof tail);
    const bool same = s && (m == sizeof tail) && (memcmp(tail, &whole[off], sizeof tail) == 0);

    purrgo_log("FS test: seek+read tail %s", same ? "OK" : "MISMATCH");
    uint8_t one;
    purrgo_log("FS test: read at EOF returns %lu (expected 0)", (unsigned long)purrgo_fs_read(f, &one, 1U));
  }
  (void)purrgo_fs_close(f);
}

/* Первый файл (не каталог) в каталоге dir: полный путь в out. false - нет файлов. Каталог закрывается. */
static bool find_file(const char *dir, char *out, size_t out_size, char *first_subdir, size_t sub_size)
{
  purrgo_dir_t *d = purrgo_fs_opendir(dir);
  bool found = false;

  if (d == NULL)
  {
    return false;
  }
  purrgo_fs_dirent_t e;

  while (!found && purrgo_fs_readdir(d, &e))
  {
    if (e.is_directory)
    {
      if ((first_subdir != NULL) && (first_subdir[0] == '\0'))
      {
        (void)purrgo_snprintf(first_subdir, sub_size, "%s/%s", dir, e.name);
      }
    }
    else
    {
      (void)purrgo_snprintf(out, out_size, "%s/%s", dir, e.name);
      found = true;
    }
  }
  purrgo_fs_closedir(d);
  return found;
}

static void test_maps(void)
{
  unsigned count = 0U;
  purrgo_dir_t *d = purrgo_fs_opendir(purrgo_fs_get_maps_path());

  if (d == NULL)
  {
    purrgo_log("FS test: opendir %s FAILED", purrgo_fs_get_maps_path());
    return;
  }
  purrgo_fs_dirent_t e;

  while (purrgo_fs_readdir(d, &e))
  {
    if (count < 16U)
    {
      purrgo_log("FS test: MAPS: %s%s", e.name, e.is_directory ? "/" : "");
    }
    count++;
  }
  purrgo_fs_closedir(d);
  purrgo_log("FS test: MAPS entries=%u", count);

  /* Файл для замера скорости: в MAPS или в первом подкаталоге (карты лежат в MAPS/<имя>/). */
  char path[PURRGO_FS_MAX_PATH];
  char sub[PURRGO_FS_MAX_PATH] = "";
  bool have = find_file(purrgo_fs_get_maps_path(), path, sizeof path, sub, sizeof sub);

  if (!have && (sub[0] != '\0'))
  {
    have = find_file(sub, path, sizeof path, NULL, 0U);
  }
  if (!have)
  {
    purrgo_log("FS test: no file to read in MAPS");
    return;
  }

  purrgo_file_t *f = purrgo_fs_open(path, FS_READ);
  uint32_t size = 0U;

  if ((f == NULL) || !purrgo_fs_size(f, &size))
  {
    purrgo_log("FS test: open %s FAILED", path);
    return;
  }
  const uint32_t t0 = HAL_GetTick();
  uint32_t total = 0U;

  while (total < READ_TOTAL)
  {
    const uint32_t n = purrgo_fs_read(f, s_buf, READ_BLK);

    total += n;
    if (n < READ_BLK)
    {
      break;
    }
  }
  const uint32_t ms = HAL_GetTick() - t0;

  purrgo_log("FS test: %s size=%lu read %lu B in %lu ms", path, (unsigned long)size, (unsigned long)total,
             (unsigned long)ms);

  /* Перемотка в середину и обратно в начало: первые 16 байт после возврата те же. */
  uint8_t head1[16];
  uint8_t head2[16];

  if ((size > 2U * READ_BLK) && purrgo_fs_seek(f, 0U) && (purrgo_fs_read(f, head1, sizeof head1) == sizeof head1) &&
      purrgo_fs_seek(f, size / 2U) && (purrgo_fs_read(f, s_buf, 16U) == 16U) && purrgo_fs_seek(f, 0U) &&
      (purrgo_fs_read(f, head2, sizeof head2) == sizeof head2))
  {
    purrgo_log("FS test: seek middle and back: head %s", (memcmp(head1, head2, sizeof head1) == 0) ? "OK" : "MISMATCH");
  }
  (void)purrgo_fs_close(f);
}

#if PURRGO_STAGE9_FS_TEST >= 2

#define TEST_PATH     "0:/PURRGO/FSTEST.TXT"
#define TEST_TMP_PATH "0:/PURRGO/FSTEST.TMP"

/* PURRGO.CFG: загрузить, сохранить, загрузить снова - значения должны совпасть, временный файл исчезнуть. */
static void test_config_save(void)
{
  static purrgo_config_t saved;
  const bool loaded = purrgo_config_load();
  const bool ok = purrgo_config_save();

  saved = app_config;

  const bool reloaded = purrgo_config_load();
  char tmp[64];

  (void)purrgo_snprintf(tmp, sizeof tmp, "%s.TMP", purrgo_fs_get_config_path());
  purrgo_log("FS test: config load=%d save=%d reload=%d same=%d tmp_left=%d", (int)loaded, (int)ok, (int)reloaded,
             (int)(memcmp(&saved, &app_config, sizeof saved) == 0), (int)purrgo_fs_exists(tmp));
  purrgo_log("FS test: LAST_UTC=%lu TZ_MIN=%d SD_LOG=%d", (unsigned long)app_config.last_utc_epoch,
             (int)app_config.tz_offset_minutes, (int)app_config.sd_log);
}

static uint32_t read_text(const char *path, char *out, uint32_t size)
{
  purrgo_file_t *f = purrgo_fs_open(path, FS_READ);
  uint32_t n = 0U;

  if (f != NULL)
  {
    n = purrgo_fs_read(f, (uint8_t *)out, size - 1U);
    (void)purrgo_fs_close(f);
  }
  out[n] = '\0';
  return n;
}

static bool put(purrgo_file_t *f, const char *text)
{
  const uint32_t len = (uint32_t)strlen(text);

  return purrgo_fs_write(f, (const uint8_t *)text, len) == len;
}

/*
 * Счётчик запусков в FSTEST.TXT (переживает перезапуск): запись во временный файл и replace, затем дозапись двух строк,
 * truncate последней и дозапись третьей. Итог: "boot=N", "line A", "line C".
 */
static void test_write(void)
{
  char text[96];
  char expect[96];
  unsigned long boot = 0UL;

  if ((read_text(TEST_PATH, text, sizeof text) > 5U) && (memcmp(text, "boot=", 5U) == 0))
  {
    for (const char *p = text + 5; (*p >= '0') && (*p <= '9'); p++)
    {
      boot = boot * 10UL + (unsigned long)(*p - '0');
    }
  }
  purrgo_log("FS test: previous boot count=%lu", boot);
  boot++;

  char line[32];

  (void)purrgo_snprintf(line, sizeof line, "boot=%lu\r\n", boot);

  purrgo_file_t *f = purrgo_fs_open(TEST_TMP_PATH, FS_WRITE_CREATE);
  bool ok = (f != NULL) && put(f, line) && purrgo_fs_sync(f);

  ok = (f != NULL) && purrgo_fs_close(f) && ok;
  ok = ok && purrgo_fs_replace(TEST_TMP_PATH, TEST_PATH);
  purrgo_log("FS test: create+sync+replace %s", ok ? "OK" : "FAILED");

  uint32_t size = 0U;

  f = purrgo_fs_open(TEST_PATH, FS_WRITE_APPEND);
  ok = (f != NULL) && put(f, "line A\r\n") && put(f, "line B\r\n") && purrgo_fs_size(f, &size) && (size >= 8U) &&
       purrgo_fs_truncate(f, size - 8U) && put(f, "line C\r\n");
  ok = (f != NULL) && purrgo_fs_close(f) && ok;

  (void)purrgo_snprintf(expect, sizeof expect, "boot=%lu\r\nline A\r\nline C\r\n", boot);
  (void)read_text(TEST_PATH, text, sizeof text);
  purrgo_log("FS test: append+truncate %s, content %s", ok ? "OK" : "FAILED",
             (strcmp(text, expect) == 0) ? "OK" : "MISMATCH");
}

/* Лог на SD: открыть (прошлый LOG.TXT -> LOG.OLD), записать пачку строк по сроку. */
static void test_sd_log(void)
{
  purrgo_logger_sd_set_enabled(true);
  purrgo_logger_sd_service(HAL_GetTick());
  for (unsigned i = 0U; i < 20U; i++)
  {
    purrgo_log("FS test: SD log line %u of 20", i + 1U);
  }
  HAL_Delay(2100U);
  purrgo_logger_sd_service(HAL_GetTick());
#if PURRGO_STAGE9_FS_TEST == 2
  purrgo_logger_sd_shutdown();
#endif
}
#endif /* PURRGO_STAGE9_FS_TEST >= 2 */

#define BENCH_BYTES (256U * 1024U)
#define BENCH_SEEKS 200U

/* Последовательное чтение блоками по 4 КБ; файл открывается заново, чтобы кэш был пуст. */
static void bench_sequential(const char *path, uint8_t read_ahead)
{
  purrgo_file_t *f = purrgo_fs_open(path, FS_READ);

  if (f == NULL)
  {
    return;
  }
  purrgo_fs_set_read_ahead(f, read_ahead);

  const uint32_t t0 = HAL_GetTick();
  uint32_t total = 0U;
  uint32_t n = READ_BLK;

  while ((total < BENCH_BYTES) && (n == READ_BLK))
  {
    n = purrgo_fs_read(f, s_buf, READ_BLK);
    total += n;
  }
  const uint32_t ms = HAL_GetTick() - t0;

  purrgo_log("FS bench: seq ra=%u: %lu B in %lu ms (%lu KB/s)", (unsigned)read_ahead, (unsigned long)total,
             (unsigned long)ms, (unsigned long)((ms != 0U) ? (total / ms) : 0U));
  (void)purrgo_fs_close(f);
}

/* Самый большой файл каталога карт (MAPS и подкаталоги первого уровня): на нём проверяется и CLMT. */
static uint32_t biggest_map_file(const char *dir, char *best, uint32_t best_size, bool descend)
{
  purrgo_dir_t *d = purrgo_fs_opendir(dir);
  purrgo_fs_dirent_t e;
  char path[PURRGO_FS_MAX_PATH];

  if (d == NULL)
  {
    return best_size;
  }
  while (purrgo_fs_readdir(d, &e))
  {
    (void)purrgo_snprintf(path, sizeof path, "%s/%s", dir, e.name);
    if (e.is_directory)
    {
      if (descend)
      {
        best_size = biggest_map_file(path, best, best_size, false);   /* слотов каталогов два */
      }
      continue;
    }
    purrgo_file_t *f = purrgo_fs_open(path, FS_READ);
    uint32_t size = 0U;

    if (f != NULL)
    {
      if (purrgo_fs_size(f, &size) && (size > best_size))
      {
        best_size = size;
        (void)purrgo_snprintf(best, PURRGO_FS_MAX_PATH, "%s", path);
      }
      (void)purrgo_fs_close(f);
    }
  }
  purrgo_fs_closedir(d);
  return best_size;
}

/* Скорости на 80 МГц (SPI 20 МГц), как у цифр старого проекта. */
static void test_speed(void)
{
  static char path[PURRGO_FS_MAX_PATH];
  const uint32_t size = biggest_map_file(purrgo_fs_get_maps_path(), path, 0U, true);

  if (size < 64U * 1024U)
  {
    purrgo_log("FS bench: no file of 64 KB or more in MAPS");
    return;
  }
  purrgo_log("FS bench: %s, %lu B", path, (unsigned long)size);
  purrgo_clock_fast();
  bench_sequential(path, 1U);
  bench_sequential(path, 8U);

  uint32_t t0 = HAL_GetTick();
  purrgo_file_t *f = purrgo_fs_open(path, FS_READ);   /* включает построение CLMT */

  if (f != NULL)
  {
    purrgo_log("FS bench: open %lu ms", (unsigned long)(HAL_GetTick() - t0));

    /* Случайные seek + 64 байта по всему файлу. */
    uint32_t x = 1U;
    uint32_t ok = 0U;

    t0 = HAL_GetTick();
    for (uint32_t i = 0U; i < BENCH_SEEKS; i++)
    {
      x = x * 1664525U + 1013904223U;
      if (purrgo_fs_seek(f, (x >> 4) % (size - 64U)) && (purrgo_fs_read(f, s_buf, 64U) == 64U))
      {
        ok++;
      }
    }
    uint32_t ms = HAL_GetTick() - t0;

    purrgo_log("FS bench: seek+read %lu of %u ok, %lu us each", (unsigned long)ok, (unsigned)BENCH_SEEKS,
               (unsigned long)(ms * 1000U / BENCH_SEEKS));

    /* Повторное чтение из кэша: 16 КБ, 16 проходов. */
    t0 = HAL_GetTick();
    for (uint32_t pass = 0U; pass < 17U; pass++)
    {
      if (pass == 1U)
      {
        t0 = HAL_GetTick();   /* первый проход заполняет кэш */
      }
      (void)purrgo_fs_seek(f, 0U);
      for (uint32_t i = 0U; i < 4U; i++)
      {
        (void)purrgo_fs_read(f, s_buf, READ_BLK);
      }
    }
    ms = HAL_GetTick() - t0;
    purrgo_log("FS bench: cached 256 KB in %lu ms", (unsigned long)ms);
    (void)purrgo_fs_close(f);
  }
  purrgo_clock_slow();
}

void purrgo_fs_selftest(void)
{
  const uint32_t t0 = HAL_GetTick();

  test_config();
  test_maps();
  test_speed();
#if PURRGO_STAGE9_FS_TEST >= 2
  test_config_save();
  test_write();
  test_sd_log();
#endif

  purrgo_log("FS test: exists(config)=%d exists(nonexistent)=%d open(nonexistent)=%s",
             (int)purrgo_fs_exists(purrgo_fs_get_config_path()), (int)purrgo_fs_exists("0:/PURRGO/NOPE_9_1_4.BIN"),
             (purrgo_fs_open("0:/PURRGO/NOPE_9_1_4.BIN", FS_READ) == NULL) ? "NULL" : "NOT NULL");

  purrgo_fs_idle_hint();
  purrgo_log("FS test: done in %lu ms, card on=%d", (unsigned long)(HAL_GetTick() - t0), (int)purrgo_sd_is_on());
  purrgo_sd_log_pins();

  /* Шаг 9.1.6: карта включается снова и остаётся без подсказки: главный цикл должен выключить её по простою. */
  (void)purrgo_fs_exists(purrgo_fs_get_config_path());
  purrgo_log("FS test: card on=%d, parking expected in %lu s", (int)purrgo_sd_is_on(),
             (unsigned long)(PURRGO_FS_PARK_TIMEOUT_MS / 1000U));
}

#endif /* PURRGO_STAGE9_FS_TEST */
