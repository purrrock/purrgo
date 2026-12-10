/*
 * Шаг 9.1.4: файловая система для ядра (purrgo/fs_hal.h), чтение. FatFs (Middlewares/FatFs) поверх sd_drv.
 *
 * Питание карты по требованию: первое обращение к ФС включает карту (purrgo_sd_power_on) и монтирует том; карта остаётся
 * включённой, пока её не выключит purrgo_fs_idle_hint() (при закрытых файлах и каталогах сразу размонтирует и снимает
 * питание). Парковка по таймауту простоя - шаг 9.1.6.
 *
 * Пока не сделано (заглушки, пустые или возвращают ошибку): запись, truncate, sync, replace (шаг 9.1.5); кэш секторов,
 * read-ahead и CLMT (шаг 9.1.6). Чтение идёт напрямую через f_read: каждый промах - обращение к карте.
 *
 * Вызывать из основного цикла (блокирующие обращения к карте), не из прерываний.
 */
#include "purrgo/fs_hal.h"

#include "purrgo/logger.h"
#include "purrgo/purrgo_format.h"

#include "ff.h"
#include "sd_drv.h"

#include <stdbool.h>
#include <stddef.h>

#define FS_MAX_FILES 14   /* как в старом проекте; FF_FS_LOCK = 14 открытых объектов (ffconf.h) */
#define FS_MAX_DIRS  2

struct purrgo_file_s
{
  FIL  fil;
  bool in_use;
  bool read_only;
};

struct purrgo_dir_s
{
  DIR  dir;
  bool in_use;
};

static FATFS s_fs;
static bool  s_mounted;
static struct purrgo_file_s s_files[FS_MAX_FILES];
static struct purrgo_dir_s  s_dirs[FS_MAX_DIRS];

static uint32_t open_objects(void)
{
  uint32_t n = 0U;

  for (size_t i = 0U; i < FS_MAX_FILES; i++)
  {
    if (s_files[i].in_use)
    {
      n++;
    }
  }
  for (size_t i = 0U; i < FS_MAX_DIRS; i++)
  {
    if (s_dirs[i].in_use)
    {
      n++;
    }
  }
  return n;
}

/* Карта включена и том смонтирован. false - карты нет или она не ответила (питание в этом случае уже снято). */
static bool fs_ready(void)
{
  if (s_mounted && purrgo_sd_is_on())
  {
    return true;
  }
  s_mounted = false;

  if (!purrgo_sd_power_on())
  {
    PURRGO_LOGE("fs: SD power on / init failed");
    return false;
  }
  const FRESULT fr = f_mount(&s_fs, "0:", 1);

  if (fr != FR_OK)
  {
    PURRGO_LOGE("fs: f_mount failed: %d", (int)fr);
    (void)f_mount(NULL, "0:", 0);
    purrgo_sd_power_off();
    return false;
  }
  s_mounted = true;
  return true;
}

void purrgo_fs_idle_hint(void)
{
  if (!s_mounted || (open_objects() != 0U))
  {
    return;   /* открытые файлы и каталоги карту не отпускают */
  }
  (void)f_mount(NULL, "0:", 0);
  s_mounted = false;
  purrgo_sd_power_off();
}

/* ------------------------------------------------------------------------- */
/* Пути                                                                       */
/* ------------------------------------------------------------------------- */

const char *purrgo_fs_get_config_path(void)  { return "0:/PURRGO/PURRGO.CFG"; }
const char *purrgo_fs_get_maps_path(void)    { return "0:/PURRGO/MAPS"; }
const char *purrgo_fs_get_tracks_path(void)  { return "0:/PURRGO/TRACKS"; }
const char *purrgo_fs_get_routes_path(void)  { return "0:/PURRGO/ROUTES"; }
const char *purrgo_fs_get_waypts_path(void)  { return "0:/PURRGO/WAYPTS"; }
const char *purrgo_fs_get_books_path(void)   { return "0:/PURRGO/BOOKS"; }

/* ------------------------------------------------------------------------- */
/* Файлы: чтение                                                              */
/* ------------------------------------------------------------------------- */

purrgo_file_t *purrgo_fs_open(const char *filepath, fs_mode_t mode)
{
  if (filepath == NULL)
  {
    return NULL;
  }
  if (mode != FS_READ)
  {
    PURRGO_LOGE("fs_open: %s: write modes are not implemented yet (step 9.1.5)", filepath);
    return NULL;
  }
  if (!fs_ready())
  {
    return NULL;
  }

  struct purrgo_file_s *file = NULL;

  for (size_t i = 0U; i < FS_MAX_FILES; i++)
  {
    if (!s_files[i].in_use)
    {
      file = &s_files[i];
      break;
    }
  }
  if (file == NULL)
  {
    PURRGO_LOGE("fs_open: %s: no free file slots", filepath);
    return NULL;
  }

  const FRESULT fr = f_open(&file->fil, filepath, FA_READ | FA_OPEN_EXISTING);

  if (fr != FR_OK)
  {
    /* Отсутствие файла или пути - штатная ситуация (проверка наличия), не ошибка. */
    if ((fr == FR_NO_FILE) || (fr == FR_NO_PATH))
    {
      PURRGO_LOGD("fs_open: %s not found (%d)", filepath, (int)fr);
    }
    else
    {
      PURRGO_LOGE("fs_open: %s error %d", filepath, (int)fr);
    }
    return NULL;
  }
  file->in_use = true;
  file->read_only = true;
  return file;
}

uint32_t purrgo_fs_read(purrgo_file_t *file, uint8_t *buffer, uint32_t size)
{
  if ((file == NULL) || !file->in_use || (buffer == NULL) || (size == 0U))
  {
    return 0U;
  }
  UINT got = 0U;
  const FRESULT fr = f_read(&file->fil, buffer, size, &got);

  if (fr != FR_OK)
  {
    PURRGO_LOGE("fs_read: error %d", (int)fr);
    return 0U;
  }
  return (uint32_t)got;
}

bool purrgo_fs_seek(purrgo_file_t *file, uint32_t offset)
{
  if ((file == NULL) || !file->in_use)
  {
    return false;
  }
  /* Для файла, открытого на чтение, FatFs сам ограничивает позицию размером файла. */
  return f_lseek(&file->fil, offset) == FR_OK;
}

bool purrgo_fs_size(purrgo_file_t *file, uint32_t *size_out)
{
  if ((file == NULL) || !file->in_use || (size_out == NULL))
  {
    return false;
  }
  *size_out = (uint32_t)f_size(&file->fil);
  return true;
}

bool purrgo_fs_close(purrgo_file_t *file)
{
  if ((file == NULL) || !file->in_use)
  {
    return false;
  }
  const FRESULT fr = f_close(&file->fil);

  if (fr != FR_OK)
  {
    PURRGO_LOGE("fs_close: error %d", (int)fr);
  }
  file->in_use = false;
  return fr == FR_OK;
}

bool purrgo_fs_exists(const char *path)
{
  if ((path == NULL) || !fs_ready())
  {
    return false;
  }
  /* fno == NULL: нужна только проверка наличия, FILINFO на стеке не нужен. */
  return f_stat(path, NULL) == FR_OK;
}

/* ------------------------------------------------------------------------- */
/* Каталоги                                                                   */
/* ------------------------------------------------------------------------- */

purrgo_dir_t *purrgo_fs_opendir(const char *path)
{
  if ((path == NULL) || !fs_ready())
  {
    return NULL;
  }

  struct purrgo_dir_s *dir = NULL;

  for (size_t i = 0U; i < FS_MAX_DIRS; i++)
  {
    if (!s_dirs[i].in_use)
    {
      dir = &s_dirs[i];
      break;
    }
  }
  if (dir == NULL)
  {
    PURRGO_LOGE("fs_opendir: %s: no free dir slots", path);
    return NULL;
  }
  if (f_opendir(&dir->dir, path) != FR_OK)
  {
    return NULL;
  }
  dir->in_use = true;
  return dir;
}

bool purrgo_fs_readdir(purrgo_dir_t *dir, purrgo_fs_dirent_t *dirent)
{
  if ((dir == NULL) || !dir->in_use || (dirent == NULL))
  {
    return false;
  }

  FILINFO fno;
  const FRESULT fr = f_readdir(&dir->dir, &fno);

  if ((fr != FR_OK) || (fno.fname[0] == '\0'))
  {
    return false;
  }
  (void)purrgo_snprintf(dirent->name, PURRGO_FS_MAX_PATH, "%s", fno.fname);
  dirent->is_directory = ((fno.fattrib & AM_DIR) != 0U);
  return true;
}

void purrgo_fs_closedir(purrgo_dir_t *dir)
{
  if ((dir == NULL) || !dir->in_use)
  {
    return;
  }
  (void)f_closedir(&dir->dir);
  dir->in_use = false;
}

/* ------------------------------------------------------------------------- */
/* Заглушки: запись (шаг 9.1.5)                                               */
/* ------------------------------------------------------------------------- */

uint32_t purrgo_fs_write(purrgo_file_t *file, const uint8_t *data, uint32_t size)
{
  (void)file;
  (void)data;
  (void)size;
  return 0U;
}

bool purrgo_fs_write_no_space(void)
{
  return false;
}

bool purrgo_fs_truncate(purrgo_file_t *file, uint32_t size)
{
  (void)file;
  (void)size;
  return false;
}

bool purrgo_fs_sync(purrgo_file_t *file)
{
  /* Файлы пока только на чтение: сбрасывать нечего. */
  return (file != NULL) && file->in_use && file->read_only;
}

bool purrgo_fs_replace(const char *src, const char *dst)
{
  (void)src;
  (void)dst;
  return false;
}

/* ------------------------------------------------------------------------- */
/* Заглушки: кэш секторов и read-ahead (шаг 9.1.6)                            */
/* ------------------------------------------------------------------------- */

void purrgo_fs_set_read_ahead(purrgo_file_t *file, uint8_t sectors)
{
  (void)file;
  (void)sectors;
}

void purrgo_fs_set_adaptive_read_ahead(purrgo_file_t *file, uint8_t max_sectors)
{
  (void)file;
  (void)max_sectors;
}

size_t purrgo_fs_cache_bytes(uint32_t sectors)
{
  (void)sectors;
  return 0U;   /* кэша в арене нет (контракт: 0 - не поддерживается) */
}

bool purrgo_fs_cache_attach(void *mem, size_t size, uint32_t sectors)
{
  (void)mem;
  (void)size;
  (void)sectors;
  return false;
}

void purrgo_fs_cache_detach(void)
{
}
