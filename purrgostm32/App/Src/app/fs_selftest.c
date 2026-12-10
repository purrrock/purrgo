/*
 * Шаг 9.1.4: проверка файловой системы ядра. См. fs_selftest.h.
 */
#include "fs_selftest.h"

#if PURRGO_STAGE9_FS_TEST

#include "purrgo/fs_hal.h"
#include "purrgo/purrgo_format.h"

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

void purrgo_fs_selftest(void)
{
  const uint32_t t0 = HAL_GetTick();

  test_config();
  test_maps();

  purrgo_log("FS test: exists(config)=%d exists(nonexistent)=%d open(nonexistent)=%s",
             (int)purrgo_fs_exists(purrgo_fs_get_config_path()), (int)purrgo_fs_exists("0:/PURRGO/NOPE_9_1_4.BIN"),
             (purrgo_fs_open("0:/PURRGO/NOPE_9_1_4.BIN", FS_READ) == NULL) ? "NULL" : "NOT NULL");

  purrgo_fs_idle_hint();
  purrgo_log("FS test: done in %lu ms, card on=%d", (unsigned long)(HAL_GetTick() - t0), (int)purrgo_sd_is_on());
  purrgo_sd_log_pins();
}

#endif /* PURRGO_STAGE9_FS_TEST */
