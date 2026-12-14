/*
 * Шаги 9.1.4 (чтение), 9.1.5 (запись), 9.1.6 (кэш, read-ahead, CLMT, парковка): файловая система для ядра (purrgo/fs_hal.h). FatFs (Middlewares/FatFs) поверх
 * sd_drv.
 *
 * Питание карты по требованию: первое обращение к ФС включает карту (purrgo_sd_power_on) и монтирует том; карта остаётся
 * включённой, пока её не выключит purrgo_fs_idle_hint() или простой PURRGO_FS_PARK_TIMEOUT_MS (purrgo_fs_service).
 * Парковка двух видов (шаг 9.1.11b):
 *   - жёсткая, когда открытых файлов и каталогов нет: том размонтируется, питание снимается;
 *   - мягкая, когда открыты только файлы на чтение (слои карты, книга): питание снимается, том остаётся смонтированным,
 *     открытые файлы, их позиции и кэш секторов сохраняются. Чтение из кэша карту не будит, промах кэша, открытие и
 *     закрытие файла включают её заново (fs_ready()). Перед продолжением проверяется, что это та же карта (серийный номер
 *     тома в загрузочном секторе); иначе том сбрасывается, открытые файлы закрываются принудительно, а purrgo_fs_take_card_changed()
 *     сообщает об этом главному циклу (карта ядра должна отпустить указатели).
 * Открытый на запись файл или каталог карту не отпускает. После ошибки обмена карта тоже выключается (мягко или жёстко): следующее
 * обращение инициализирует её заново (вынули и вставили).
 *
 * Файлы FS_READ читаются через кэш секторов (fs_cache.c): seek только запоминает позицию, карта нужна при промахе.
 * Read-ahead читает при промахе блок секторов одним запросом. Большие файлы (карты) получают CLMT: быстрый seek.
 *
 * Запись при низком питании запрещает ядро (purrgo/supply.h), не этот модуль.
 *
 * Вызывать из основного цикла (блокирующие обращения к карте), не из прерываний.
 */
#include "purrgo/fs_hal.h"

#include "purrgo/hw_fault.h"
#include "purrgo/logger.h"
#include "purrgo/purrgo_format.h"

#include "purrgo/system_time.h"

#include "ff.h"
#include "diskio.h"
#include "fs_port.h"
#include "fs_stats.h"
#include "node_port.h"
#include "sd_drv.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#define FS_MAX_FILES PURRGO_FS_MAX_FILES
#define FS_MAX_DIRS  2

/*
 * CLMT (fast seek FatFs): без неё f_lseek() назад идёт по цепочке кластеров от начала файла (для карты в 95 МБ около
 * 10 мс). Таблица строится при открытии файла от FS_CLMT_MIN_SIZE; FS_CLMT_ENTRIES = 64 хватает на 31 фрагмент.
 */
#define FS_CLMT_MIN_SIZE (256U * 1024U)
#define FS_CLMT_ENTRIES  64U

_Static_assert(PURRGO_FS_READ_AHEAD_MAX_SECTORS < PURRGO_FS_LRU_ENTRIES, "read-ahead block must fit into the cache");

struct purrgo_file_s
{
  FIL  fil;
  bool in_use;
  bool read_only;
  /* Только для FS_READ: */
  uint32_t pos;        /* позиция чтения; f_lseek - только при промахе кэша */
  uint32_t ra_next;    /* адаптивный read-ahead: сектор за концом последнего прочитанного блока */
  uint8_t  read_ahead; /* секторов за запрос при промахе (1 - по одному), у адаптивного - максимум */
  uint8_t  ra_cur;     /* размер последнего блока */
  bool     ra_adaptive;
  DWORD    clmt[FS_CLMT_ENTRIES];
};

/*
 * Внутренние флаги FIL::flag из ff.c (в ff.h не экспортируются), значения сверены с FatFs R0.16 (FF_DEFINED 80386).
 * Нужны обходному пути в purrgo_fs_close().
 */
#define FS_FA_MODIFIED 0x40U
#define FS_FA_DIRTY    0x80U
_Static_assert(FF_DEFINED == 80386, "FatFs updated: recheck FA_MODIFIED/FA_DIRTY workaround in purrgo_fs_close");

struct purrgo_dir_s
{
  DIR  dir;
  bool in_use;
};

static FATFS s_fs;
static bool  s_mounted;
static bool  s_write_no_space;   /* последняя запись не поместилась на том */
static struct purrgo_file_s s_files[FS_MAX_FILES];
static struct purrgo_dir_s  s_dirs[FS_MAX_DIRS];
static uint32_t s_last_use_ms;   /* отсчёт простоя для парковки */
static uint32_t s_vol_id;        /* серийный номер смонтированного тома (проверка, что после мягкой парковки та же карта) */
static bool     s_card_changed;  /* карта оказалась другой: ждёт purrgo_fs_take_card_changed() */
static bool     s_disabled;      /* узел SD признан неисправным (hw_health.h): карта не включается до пробы */
/* Буфер многосекторного чтения. */
static uint8_t s_ra_buf[PURRGO_FS_READ_AHEAD_MAX_SECTORS * PURRGO_FS_SECTOR_SIZE] __attribute__((aligned(4)));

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

static void make_dir(const char *path)
{
  const FRESULT fr = f_mkdir(path);

  if ((fr != FR_OK) && (fr != FR_EXIST))
  {
    PURRGO_LOGE("fs: mkdir %s error %d", path, (int)fr);
  }
}

/* Структура каталогов прибора (как в старом проекте). LOGS создаётся последним и служит признаком, что всё на месте. */
static void make_tree(void)
{
  if (f_stat("0:/PURRGO/LOGS", NULL) == FR_OK)
  {
    return;
  }
  make_dir("0:/PURRGO");
  make_dir(purrgo_fs_get_maps_path());
  make_dir(purrgo_fs_get_tracks_path());
  make_dir(purrgo_fs_get_books_path());
  make_dir(purrgo_fs_get_waypts_path());
  make_dir(purrgo_fs_get_routes_path());
  make_dir("0:/PURRGO/LOGS");
}

/* Серийный номер тома из загрузочного сектора (FAT12/16 - смещение 0x27, FAT32 - 0x43). Карта должна быть включена. */
static bool read_vol_id(uint32_t *id)
{
  if (disk_read(0U, s_ra_buf, s_fs.volbase, 1U) != RES_OK)
  {
    return false;
  }

  const uint32_t off = (s_fs.fs_type == FS_FAT32) ? 0x43U : 0x27U;

  *id = (uint32_t)s_ra_buf[off] | ((uint32_t)s_ra_buf[off + 1U] << 8) | ((uint32_t)s_ra_buf[off + 2U] << 16) |
        ((uint32_t)s_ra_buf[off + 3U] << 24);
  return true;
}

/* Том и все открытые объекты сбрасываются (карты нет или она другая). Указатели у владельцев становятся недействительными:
 * чтение и закрытие такого файла возвращает ошибку, новые файлы открываются заново. */
static void drop_volume(void)
{
  (void)f_mount(NULL, "0:", 0);   /* FatFs освобождает таблицу блокировок */
  for (size_t i = 0U; i < FS_MAX_FILES; i++)
  {
    if (s_files[i].in_use)
    {
      s_files[i].in_use = false;
      purrgo_fs_cache_drop((uint8_t)i);
    }
  }
  for (size_t i = 0U; i < FS_MAX_DIRS; i++)
  {
    s_dirs[i].in_use = false;
  }
  s_mounted = false;
  purrgo_sd_power_off();
}

/* Включить карту и запомнить момент: при выключении в лог идёт, сколько она была под питанием (замер цены записи трека). */
static uint32_t s_sd_on_ms;

static bool sd_power_on_timed(void)
{
  if (!purrgo_sd_is_on())
  {
    s_sd_on_ms = purrgo_system_time_ms();
  }
  return purrgo_sd_power_on();
}

/*
 * Сбой карты (hw_health.h). Карты нет (Detect_SD) - действие пользователя, а не отказ: эпизод сбоя заканчивается.
 * Сообщение с кодом уходит в лог и счётчик отказов, звук один на эпизод.
 */
static void sd_fault(const char *what, int code)
{
  if (purrgo_sd_card_seen())
  {
    purrgo_hw_fault(PURRGO_HWF_SD, "%s (%d)", what, code);
  }
  else
  {
    PURRGO_LOGW("fs: no card (Detect_SD), %s (%d)", what, code);
    purrgo_hw_fault_clear(PURRGO_HWF_SD);
  }
}

/* Ошибка FatFs при обмене с уже смонтированной картой: сбой железа, а не ошибка файла. */
static void io_error(FRESULT fr)
{
  if ((fr == FR_DISK_ERR) || (fr == FR_NOT_READY) || (fr == FR_INT_ERR))
  {
    sd_fault("I/O error", (int)fr);
  }
}

/* Обмен с картой прошёл: открытый эпизод сбоя (разовая ошибка) закончен. */
static void io_ok(void)
{
  if (purrgo_hw_fault_active(PURRGO_HWF_SD))
  {
    purrgo_hw_fault_clear(PURRGO_HWF_SD);
  }
}

/* Карта включена и том смонтирован. false - карты нет, она не ответила или узел отключён (питание в этом случае снято). */
static bool fs_ready(void)
{
  s_last_use_ms = purrgo_system_time_ms();
  if (s_disabled)
  {
    return false;
  }
#if (PURRGO_STAGE9_FAULT_INJECT) & PURRGO_FAULT_INJECT_SD
  purrgo_hw_fault(PURRGO_HWF_SD, "injected: card does not answer");
  return false;
#endif
  if (s_mounted && purrgo_sd_is_on())
  {
    return true;
  }
  if (s_mounted)
  {
    /* Мягкая парковка: питание снято, том и открытые файлы на месте. Включить и убедиться, что карта та же. */
    uint32_t id = 0U;
    const bool on = sd_power_on_timed();

    if (on && read_vol_id(&id) && (id == s_vol_id))
    {
      io_ok();
      return true;
    }
    if (!on)
    {
      sd_fault("power on / init after soft park failed", 0);
    }
    PURRGO_LOGE("fs: card after soft park is gone or changed, volume dropped");
    drop_volume();
    s_card_changed = true;
    return false;
  }

  if (!sd_power_on_timed())
  {
    PURRGO_LOGE("fs: SD power on / init failed");
    sd_fault("power on / init failed", 0);
    return false;
  }
  const FRESULT fr = f_mount(&s_fs, "0:", 1);

  if ((fr != FR_OK) || !read_vol_id(&s_vol_id))
  {
    PURRGO_LOGE("fs: f_mount failed: %d", (int)fr);
    (void)f_mount(NULL, "0:", 0);
    sd_fault("mount failed", (int)fr);
    purrgo_sd_power_off();
    return false;
  }
  s_mounted = true;
  io_ok();
  make_tree();
  return true;
}

void purrgo_fs_unmount(void)
{
  /* Ядро к этому моменту всё записываемое закрыло; здесь страховка от потери данных. fs_ready() - карта под питанием. */
  for (size_t i = 0U; i < FS_MAX_FILES; i++)
  {
    if (s_files[i].in_use && !s_files[i].read_only && fs_ready())
    {
      (void)f_close(&s_files[i].fil);
      s_files[i].in_use = false;
    }
  }
  drop_volume();
  s_card_changed = false;
}

void purrgo_fs_node_disable(void)
{
  s_disabled = true;
  /* Ядро файлы трека и карты уже закрыло (best effort). Оставшиеся указатели делаем недействительными, не обращаясь к карте
   * (она может не отвечать): том сбрасывается, питание снимается. */
  drop_volume();
  s_card_changed = false;
  PURRGO_LOGW("fs: SD node is switched off");
}

bool purrgo_fs_node_probe(void)
{
  s_disabled = false;

  const bool ok = fs_ready();

  if (ok)
  {
    purrgo_hw_fault_clear(PURRGO_HWF_SD);   /* проба удалась: узел сообщает, что исправен */
    purrgo_fs_idle_hint();                  /* карта нужна была только для пробы */
  }
  return ok;
}

bool purrgo_fs_is_disabled(void)
{
  return s_disabled;
}

/* Карту можно выключить: нет каталогов и файлов на запись (файлы на чтение при мягкой парковке сохраняются). */
static bool card_can_park(void)
{
  for (size_t i = 0U; i < FS_MAX_DIRS; i++)
  {
    if (s_dirs[i].in_use)
    {
      return false;
    }
  }
  for (size_t i = 0U; i < FS_MAX_FILES; i++)
  {
    if (s_files[i].in_use && !s_files[i].read_only)
    {
      return false;
    }
  }
  return true;
}

void purrgo_fs_idle_hint(void)
{
  if (!s_mounted || !card_can_park())
  {
    return;   /* открытые на запись файлы и каталоги карту не отпускают */
  }
  if (open_objects() == 0U)
  {
    (void)f_mount(NULL, "0:", 0);
    s_mounted = false;
  }
  /* Иначе мягкая парковка: том остаётся смонтированным, открытые файлы на чтение живут дальше. */
  if (purrgo_sd_is_on())
  {
    PURRGO_LOGI("fs: SD off, was on %lu ms", (unsigned long)(purrgo_system_time_ms() - s_sd_on_ms));
  }
  purrgo_sd_power_off();
}

bool purrgo_fs_take_card_changed(void)
{
  const bool changed = s_card_changed;

  s_card_changed = false;
  return changed;
}

uint32_t purrgo_fs_next_ms(uint32_t now_ms)
{
  if ((PURRGO_FS_PARK_TIMEOUT_MS == 0U) || !s_mounted || !purrgo_sd_is_on() || !card_can_park())
  {
    return UINT32_MAX;
  }
  const uint32_t idle = now_ms - s_last_use_ms;

  return (idle >= PURRGO_FS_PARK_TIMEOUT_MS) ? 0U : (PURRGO_FS_PARK_TIMEOUT_MS - idle);
}

void purrgo_fs_service(uint32_t now_ms)
{
  if (purrgo_fs_next_ms(now_ms) == 0U)
  {
    PURRGO_LOGI("fs: SD idle %lu ms, parking", (unsigned long)(now_ms - s_last_use_ms));
    purrgo_fs_idle_hint();
  }
}

/* Ошибка обмена с картой: выключить её, если это ничего не оборвёт (открытых объектов нет). */
static void drop_card_on_error(FRESULT fr)
{
  io_error(fr);
  if ((fr == FR_DISK_ERR) || (fr == FR_NOT_READY))
  {
    purrgo_fs_idle_hint();
  }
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
/* Счётчики для профилировки (fs_stats.h)                                    */
/* ------------------------------------------------------------------------- */

static purrgo_fs_stats_t s_stats;

void purrgo_fs_stats_take(purrgo_fs_stats_t *out)
{
  if (out != NULL)
  {
    *out = s_stats;
  }
  s_stats = (purrgo_fs_stats_t){0};
}

/* ------------------------------------------------------------------------- */
/* Файлы                                                                   */
/* ------------------------------------------------------------------------- */

purrgo_file_t *purrgo_fs_open(const char *filepath, fs_mode_t mode)
{
  BYTE ff_mode;

  if (filepath == NULL)
  {
    return NULL;
  }
  switch (mode)
  {
    case FS_READ:         ff_mode = FA_READ | FA_OPEN_EXISTING;  break;
    case FS_WRITE_CREATE: ff_mode = FA_WRITE | FA_CREATE_ALWAYS; break;
    case FS_WRITE_APPEND: ff_mode = FA_WRITE | FA_OPEN_APPEND;   break;   /* создаёт файл, если его нет */
    default:              return NULL;
  }
  if (!fs_ready())
  {
    return NULL;
  }
  const uint32_t t_open = purrgo_system_time_ms();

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

  const FRESULT fr = f_open(&file->fil, filepath, ff_mode);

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
    drop_card_on_error(fr);
    return NULL;
  }
  file->in_use = true;
  file->read_only = (mode == FS_READ);
  file->pos = 0U;
  file->read_ahead = 1U;
  file->ra_adaptive = false;
  file->ra_cur = 1U;
  file->ra_next = UINT32_MAX;
  purrgo_fs_cache_drop((uint8_t)(file - s_files));

  if (file->read_only && (f_size(&file->fil) >= FS_CLMT_MIN_SIZE))
  {
    file->clmt[0] = FS_CLMT_ENTRIES;
    file->fil.cltbl = file->clmt;

    const FRESULT res = f_lseek(&file->fil, CREATE_LINKMAP);

    if (res != FR_OK)   /* фрагментов больше, чем помещается: обычный seek */
    {
      PURRGO_LOGW("fs_open: %s CLMT off: error %d, needs %lu entries", filepath, (int)res, (unsigned long)file->clmt[0]);
      file->fil.cltbl = NULL;
    }
  }
  if (file->read_only)
  {
    s_stats.opens++;
    s_stats.open_ms += (uint32_t)(purrgo_system_time_ms() - t_open);
  }
  return file;
}

/*
 * Промах кэша: прочитать блок секторов одним f_read (многосекторное чтение SD) и положить в кэш. Размер блока:
 *  - обычный: read_ahead секторов, начало выровнено по read_ahead;
 *  - адаптивный: 1 сектор, а если промах пришёлся на сектор сразу за прошлым блоком, вдвое больше прошлого (до
 *    read_ahead), начало - нужный сектор.
 * Запрошенный сектор кладётся последним (самый свежий). valid - сколько байт в нём есть.
 */
static const uint8_t *read_miss(purrgo_file_t *file, uint32_t sector, uint32_t *valid)
{
  /* Промах кэша - единственное, что читает карту у открытого файла: после мягкой парковки сначала включить её. Карта могла
   * оказаться другой: тогда файл уже закрыт принудительно. */
  if (!fs_ready() || !file->in_use)
  {
    return NULL;
  }

  uint32_t n = file->read_ahead;
  uint32_t base = sector;

  if (file->ra_adaptive)
  {
    const uint32_t grown = (uint32_t)file->ra_cur * 2U;

    n = (file->ra_next != sector) ? 1U : ((grown < n) ? grown : n);
  }
  else
  {
    base = sector - (sector % n);
  }

  const uint32_t t_miss = purrgo_system_time_ms();
  const FSIZE_t offset = (FSIZE_t)base * PURRGO_FS_SECTOR_SIZE;
  UINT got = 0U;
  FRESULT fr = (f_tell(&file->fil) == offset) ? FR_OK : f_lseek(&file->fil, offset);

  if (fr == FR_OK)
  {
    fr = f_read(&file->fil, s_ra_buf, (UINT)(n * PURRGO_FS_SECTOR_SIZE), &got);
  }

  s_stats.misses++;
  s_stats.miss_sectors += ((uint32_t)got + PURRGO_FS_SECTOR_SIZE - 1U) / PURRGO_FS_SECTOR_SIZE;
  s_stats.miss_ms += (uint32_t)(purrgo_system_time_ms() - t_miss);

  const uint32_t wanted = (sector - base) * PURRGO_FS_SECTOR_SIZE;

  if ((fr != FR_OK) || (got <= wanted))
  {
    PURRGO_LOGE("fs_read: error %d at sector %lu", (int)fr, (unsigned long)sector);
    io_error(fr);
    return NULL;
  }
  io_ok();
  file->ra_cur = (uint8_t)n;
  file->ra_next = base + ((uint32_t)got + PURRGO_FS_SECTOR_SIZE - 1U) / PURRGO_FS_SECTOR_SIZE;

  const uint8_t slot = (uint8_t)(file - s_files);

  for (uint32_t off = 0U; off < got; off += PURRGO_FS_SECTOR_SIZE)
  {
    if (off != wanted)
    {
      const uint32_t left = got - off;

      (void)purrgo_fs_cache_put(slot, base + off / PURRGO_FS_SECTOR_SIZE, &s_ra_buf[off],
                                (left < PURRGO_FS_SECTOR_SIZE) ? left : PURRGO_FS_SECTOR_SIZE);
    }
  }
  *valid = ((got - wanted) < PURRGO_FS_SECTOR_SIZE) ? (got - wanted) : PURRGO_FS_SECTOR_SIZE;
  return purrgo_fs_cache_put(slot, sector, &s_ra_buf[wanted], *valid);
}

uint32_t purrgo_fs_read(purrgo_file_t *file, uint8_t *buffer, uint32_t size)
{
  /* Файлы, открытые на запись, не читаются. */
  if ((file == NULL) || !file->in_use || !file->read_only || (buffer == NULL))
  {
    return 0U;
  }
  const uint32_t fsize = (uint32_t)f_size(&file->fil);
  const uint32_t left = (file->pos < fsize) ? (fsize - file->pos) : 0U;
  const uint32_t want = (size < left) ? size : left;
  uint32_t done = 0U;

  while (done < want)
  {
    const uint32_t sector = file->pos / PURRGO_FS_SECTOR_SIZE;
    const uint32_t in_sector = file->pos % PURRGO_FS_SECTOR_SIZE;
    uint32_t valid = PURRGO_FS_SECTOR_SIZE;   /* в кэше хвост файла дополнен нулями, а want его не выходит */
    const uint8_t *data = purrgo_fs_cache_find((uint8_t)(file - s_files), sector);

    if (data == NULL)
    {
      data = read_miss(file, sector, &valid);
    }
    if ((data == NULL) || (valid <= in_sector))
    {
      break;
    }
    uint32_t n = valid - in_sector;

    if (n > (want - done))
    {
      n = want - done;
    }
    memcpy(&buffer[done], &data[in_sector], n);
    done += n;
    file->pos += n;
  }
  s_stats.reads++;
  s_stats.read_bytes += done;
  return done;
}

bool purrgo_fs_seek(purrgo_file_t *file, uint32_t offset)
{
  if ((file == NULL) || !file->in_use)
  {
    return false;
  }
  /* Позиция не дальше конца файла: на файле, открытом на запись, f_lseek за конец увеличил бы его. */
  const uint32_t size = (uint32_t)f_size(&file->fil);
  const uint32_t pos = (offset > size) ? size : offset;

  if (file->read_only)
  {
    file->pos = pos;   /* без обращения к карте */
    return true;
  }
  return f_lseek(&file->fil, pos) == FR_OK;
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
  /* f_close() обращается к тому (validate), поэтому после мягкой парковки карту нужно включить. */
  if (!fs_ready() || !file->in_use)
  {
    return false;
  }
  const FRESULT fr = f_close(&file->fil);

  if (fr != FR_OK)
  {
    PURRGO_LOGE("fs_close: error %d", (int)fr);
    /*
     * f_close() при ошибке внутреннего f_sync() не освобождает запись в таблице блокировок (FF_FS_LOCK), и повторное
     * открытие того же файла вернуло бы FR_LOCKED. Данные уже потеряны: снимаем признак "изменён" и закрываем снова.
     */
    if (file->fil.obj.fs != NULL)
    {
      file->fil.flag &= (BYTE)~(FS_FA_MODIFIED | FS_FA_DIRTY);
      (void)f_close(&file->fil);
    }
  }
  file->in_use = false;
  purrgo_fs_cache_drop((uint8_t)(file - s_files));
  s_last_use_ms = purrgo_system_time_ms();   /* простой отсчитывается от последнего закрытия */
  drop_card_on_error(fr);
  if (fr == FR_OK)
  {
    io_ok();
  }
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
  s_last_use_ms = purrgo_system_time_ms();
}

/* ------------------------------------------------------------------------- */
/* Запись                                                                     */
/* ------------------------------------------------------------------------- */

static bool writable(const purrgo_file_t *file)
{
  return (file != NULL) && file->in_use && !file->read_only;
}

uint32_t purrgo_fs_write(purrgo_file_t *file, const uint8_t *data, uint32_t size)
{
  if (!writable(file) || (data == NULL) || (size == 0U))
  {
    return 0U;
  }
  s_write_no_space = false;

  UINT put = 0U;
  const FRESULT fr = f_write(&file->fil, data, size, &put);

  if (fr != FR_OK)
  {
    PURRGO_LOGE("fs_write: error %d", (int)fr);
    io_error(fr);
  }
  else if (put < size)
  {
    /* Полный том: FatFs возвращает FR_OK и меньшее число байт. */
    s_write_no_space = true;
    PURRGO_LOGE("fs_write: no space left on card (%u of %u bytes)", (unsigned)put, (unsigned)size);
  }
  else
  {
    io_ok();
  }
  return (uint32_t)put;
}

bool purrgo_fs_write_no_space(void)
{
  return s_write_no_space;
}

bool purrgo_fs_truncate(purrgo_file_t *file, uint32_t size)
{
  if (!writable(file) || (size > (uint32_t)f_size(&file->fil)))
  {
    return false;
  }
  /* f_truncate() режет файл по текущей позиции, позиция остаётся в новом конце файла. */
  FRESULT fr = f_lseek(&file->fil, size);

  if (fr == FR_OK)
  {
    fr = f_truncate(&file->fil);
  }
  if (fr != FR_OK)
  {
    PURRGO_LOGE("fs_truncate: error %d", (int)fr);
    io_error(fr);
  }
  return fr == FR_OK;
}

bool purrgo_fs_sync(purrgo_file_t *file)
{
  if ((file == NULL) || !file->in_use)
  {
    return false;
  }
  const FRESULT fr = f_sync(&file->fil);

  if (fr != FR_OK)
  {
    PURRGO_LOGE("fs_sync: error %d", (int)fr);
    io_error(fr);
  }
  else
  {
    io_ok();
  }
  return fr == FR_OK;
}

bool purrgo_fs_replace(const char *src, const char *dst)
{
  /* Без этой проверки отсутствие src стоило бы удаления dst. */
  if ((src == NULL) || (dst == NULL) || !fs_ready() || (f_stat(src, NULL) != FR_OK))
  {
    return false;
  }
  /* f_rename() не перезаписывает существующий файл: сначала удаляем (восстановление после обрыва - в config.c). */
  FRESULT fr = f_unlink(dst);

  if ((fr != FR_OK) && (fr != FR_NO_FILE) && (fr != FR_NO_PATH))
  {
    PURRGO_LOGE("fs_replace: unlink %s error %d", dst, (int)fr);
    drop_card_on_error(fr);
    return false;
  }
  fr = f_rename(src, dst);
  if (fr != FR_OK)
  {
    PURRGO_LOGE("fs_replace: rename %s error %d", src, (int)fr);
    drop_card_on_error(fr);
    return false;
  }
  return true;
}

/* ------------------------------------------------------------------------- */
/* Read-ahead (кэш в арене - fs_cache.c)                                      */
/* ------------------------------------------------------------------------- */

static uint8_t clamp_sectors(uint8_t sectors)
{
  if (sectors < 1U)
  {
    return 1U;
  }
  return (sectors > PURRGO_FS_READ_AHEAD_MAX_SECTORS) ? (uint8_t)PURRGO_FS_READ_AHEAD_MAX_SECTORS : sectors;
}

void purrgo_fs_set_read_ahead(purrgo_file_t *file, uint8_t sectors)
{
  if ((file != NULL) && file->in_use && file->read_only)
  {
    file->read_ahead = clamp_sectors(sectors);
    file->ra_adaptive = false;
  }
}

void purrgo_fs_set_adaptive_read_ahead(purrgo_file_t *file, uint8_t max_sectors)
{
  if ((file != NULL) && file->in_use && file->read_only)
  {
    file->read_ahead = clamp_sectors(max_sectors);
    file->ra_adaptive = (file->read_ahead > 1U);
    file->ra_cur = 1U;
    file->ra_next = UINT32_MAX;
  }
}
