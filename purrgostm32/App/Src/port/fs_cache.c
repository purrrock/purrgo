/*
 * Шаг 9.1.6: кэш секторов файлов (512 Б), перенесён из old-stm32-final:stm32/port/storage/fs_hal_stm32.c в отдельный файл. Только
 * память и учёт: с картой работает fs_hal.c.
 *
 * Память двух видов: встроенный маленький (PURRGO_FS_LRU_ENTRIES секторов, статический RAM) есть всегда; большой в арене
 * (purrgo_fs_cache_attach) подключается на время режима карты. Хэш-таблица для поиска, двусвязный список LRU для
 * вытеснения и список свободных записей: поиск и вытеснение O(1).
 */
#include "purrgo/fs_hal.h"

#include "fs_port.h"

#include <string.h>

#define CACHE_NONE 0xFFFFu
#define CACHE_MAX_SECTORS 4096u

/* Поиск по хэшу сектор-файл: бакетов 2 * записей, степень двойки. */
#define SMALL_BUCKETS (PURRGO_FS_LRU_ENTRIES * 2)

_Static_assert(PURRGO_FS_READ_AHEAD_MAX_SECTORS < PURRGO_FS_LRU_ENTRIES,
               "read-ahead блок должен помещаться в LRU-кэш");
_Static_assert((SMALL_BUCKETS & (SMALL_BUCKETS - 1)) == 0,
               "PURRGO_FS_LRU_ENTRIES должно быть степенью двойки");

typedef struct {
    uint32_t sector;     /* номер сектора в файле */
    uint16_t prev;       /* к более свежей записи (к head) */
    uint16_t next;       /* к более давней (к tail); у свободных - следующая свободная */
    uint16_t hnext;      /* следующая запись в том же бакете */
    uint8_t  slot;       /* слот файла */
    uint8_t  valid;
} cache_meta_t;

typedef struct {
    cache_meta_t *meta;
    uint8_t *data;
    uint16_t *bucket;
    uint32_t count;
    uint32_t bucket_mask;
    uint16_t head;       /* самая свежая запись */
    uint16_t tail;       /* самая давняя запись */
    uint16_t free_head;
    uint16_t slot_used[PURRGO_FS_MAX_FILES];   /* записей кэша у каждого файла */
} sector_cache_t;

static cache_meta_t s_small_meta[PURRGO_FS_LRU_ENTRIES];
static uint16_t s_small_bucket[SMALL_BUCKETS];
static uint8_t s_small_data[PURRGO_FS_LRU_ENTRIES * PURRGO_FS_SECTOR_SIZE] __attribute__((aligned(4)));
static sector_cache_t s_small = {
    .meta = s_small_meta, .data = s_small_data, .bucket = s_small_bucket,
    .count = PURRGO_FS_LRU_ENTRIES, .bucket_mask = SMALL_BUCKETS - 1u,
};
static sector_cache_t s_big;
static sector_cache_t *g_cache;     /* активный кэш; NULL до первого обращения */

static uint32_t cache_hash(uint8_t slot, uint32_t sector) {
    uint32_t h = sector * 0x9E3779B1u + (uint32_t)slot * 0x85EBCA6Bu;
    return h ^ (h >> 15);
}

static void cache_reset(sector_cache_t* c) {
    for (uint32_t i = 0; i < c->count; i++) {
        c->meta[i].valid = 0;
        c->meta[i].next = (i + 1u < c->count) ? (uint16_t)(i + 1u) : CACHE_NONE;
    }
    for (uint32_t i = 0; i <= c->bucket_mask; i++) {
        c->bucket[i] = CACHE_NONE;
    }
    c->free_head = (c->count != 0u) ? 0u : CACHE_NONE;
    c->head = CACHE_NONE;
    c->tail = CACHE_NONE;
    memset(c->slot_used, 0, sizeof(c->slot_used));
}

static sector_cache_t* cache_active(void) {
    if (g_cache == NULL) {
        cache_reset(&s_small);
        g_cache = &s_small;
    }
    return g_cache;
}

static uint8_t* cache_data(const sector_cache_t* c, uint16_t i) {
    return c->data + (size_t)i * PURRGO_FS_SECTOR_SIZE;
}

static void lru_unlink(sector_cache_t* c, uint16_t i) {
    const uint16_t p = c->meta[i].prev;
    const uint16_t n = c->meta[i].next;
    if (p != CACHE_NONE) c->meta[p].next = n; else c->head = n;
    if (n != CACHE_NONE) c->meta[n].prev = p; else c->tail = p;
}

static void lru_push_head(sector_cache_t* c, uint16_t i) {
    c->meta[i].prev = CACHE_NONE;
    c->meta[i].next = c->head;
    if (c->head != CACHE_NONE) c->meta[c->head].prev = i; else c->tail = i;
    c->head = i;
}

static void cache_touch(sector_cache_t* c, uint16_t i) {
    if (c->head == i) return;
    lru_unlink(c, i);
    lru_push_head(c, i);
}

static void bucket_remove(sector_cache_t* c, uint16_t i) {
    const uint32_t b = cache_hash(c->meta[i].slot, c->meta[i].sector) & c->bucket_mask;
    uint16_t prev = CACHE_NONE;
    uint16_t cur = c->bucket[b];
    while (cur != CACHE_NONE && cur != i) {
        prev = cur;
        cur = c->meta[cur].hnext;
    }
    if (cur != i) return;
    if (prev == CACHE_NONE) c->bucket[b] = c->meta[i].hnext; else c->meta[prev].hnext = c->meta[i].hnext;
}

/* Запись выбывает из списка, из хэша и становится свободной. */
static void cache_evict(sector_cache_t* c, uint16_t i) {
    lru_unlink(c, i);
    bucket_remove(c, i);
    if (c->slot_used[c->meta[i].slot] != 0u) c->slot_used[c->meta[i].slot]--;
    c->meta[i].valid = 0;
    c->meta[i].next = c->free_head;
    c->free_head = i;
}

/* Индекс записи кэша с данным сектором файла или CACHE_NONE. */
static uint16_t cache_find(sector_cache_t* c, uint8_t slot, uint32_t sector) {
    uint16_t i = c->bucket[cache_hash(slot, sector) & c->bucket_mask];
    while (i != CACHE_NONE) {
        if (c->meta[i].sector == sector && c->meta[i].slot == slot) return i;
        i = c->meta[i].hnext;
    }
    return CACHE_NONE;
}

/* Новая запись под сектор (самая давняя вытесняется) становится самой свежей. */
static uint16_t cache_insert(sector_cache_t* c, uint8_t slot, uint32_t sector) {
    if (c->free_head == CACHE_NONE) {
        cache_evict(c, c->tail);
    }
    const uint16_t i = c->free_head;
    c->free_head = c->meta[i].next;

    c->meta[i].sector = sector;
    c->meta[i].slot = slot;
    c->meta[i].valid = 1;
    const uint32_t b = cache_hash(slot, sector) & c->bucket_mask;
    c->meta[i].hnext = c->bucket[b];
    c->bucket[b] = i;
    lru_push_head(c, i);
    c->slot_used[slot]++;
    return i;
}

static void cache_invalidate_slot(sector_cache_t* c, uint8_t slot) {
    if (c->slot_used[slot] == 0u) return;
    for (uint32_t i = 0; i < c->count; i++) {
        if (c->meta[i].valid && c->meta[i].slot == slot) {
            cache_evict(c, (uint16_t)i);
        }
    }
}

/* ---- Большой кэш в арене ------------------------------------------------- */

static uint32_t pow2_at_least(uint32_t v) {
    uint32_t p = 1u;
    while (p < v) p <<= 1;
    return p;
}

/* Раскладка кэша в одном блоке памяти: meta | bucket | data. */
static size_t cache_layout(uint32_t sectors, size_t* bucket_off, size_t* data_off, uint32_t* buckets) {
    const uint32_t nb = pow2_at_least(sectors * 2u);
    const size_t meta_bytes = ((size_t)sectors * sizeof(cache_meta_t) + 7u) & ~(size_t)7u;
    const size_t bucket_bytes = (((size_t)nb * sizeof(uint16_t)) + 7u) & ~(size_t)7u;
    *bucket_off = meta_bytes;
    *data_off = meta_bytes + bucket_bytes;
    *buckets = nb;
    return *data_off + (size_t)sectors * PURRGO_FS_SECTOR_SIZE;
}

size_t purrgo_fs_cache_bytes(uint32_t sectors) {
    if (sectors <= PURRGO_FS_READ_AHEAD_MAX_SECTORS || sectors > CACHE_MAX_SECTORS) return 0u;
    size_t bucket_off, data_off;
    uint32_t buckets;
    return cache_layout(sectors, &bucket_off, &data_off, &buckets);
}

bool purrgo_fs_cache_attach(void* mem, size_t size, uint32_t sectors) {
    const size_t need = purrgo_fs_cache_bytes(sectors);
    if (mem == NULL || need == 0u || size < need || ((uintptr_t)mem & 7u) != 0u) {
        return false;
    }

    size_t bucket_off, data_off;
    uint32_t buckets;
    (void)cache_layout(sectors, &bucket_off, &data_off, &buckets);

    uint8_t* base = (uint8_t*)mem;
    s_big.meta = (cache_meta_t*)base;
    s_big.bucket = (uint16_t*)(base + bucket_off);
    s_big.data = base + data_off;
    s_big.count = sectors;
    s_big.bucket_mask = buckets - 1u;
    cache_reset(&s_big);
    g_cache = &s_big;
    return true;
}

void purrgo_fs_cache_detach(void) {
    if (g_cache == &s_big) {
        memset(&s_big, 0, sizeof(s_big));
        cache_reset(&s_small);
        g_cache = &s_small;
    }
}

/*
 * Копирование сектора в кэш. Для целого выровненного сектора - словами, по 8 за итерацию: memcpy из newlib-nano
 * побайтный и стоил около 40 мкс на сектор (замер старого проекта).
 */
typedef uint32_t __attribute__((may_alias)) sector_word_t;

static void copy_sector_in(uint8_t* dst, const uint8_t* src, uint32_t valid) {
    if (valid == PURRGO_FS_SECTOR_SIZE && (((uintptr_t)dst | (uintptr_t)src) & 3u) == 0u) {
        sector_word_t* d = (sector_word_t*)dst;
        const sector_word_t* s = (const sector_word_t*)src;
        for (uint32_t i = 0; i < PURRGO_FS_SECTOR_SIZE / 4u; i += 8u) {
            const uint32_t a0 = s[i], a1 = s[i + 1], a2 = s[i + 2], a3 = s[i + 3];
            const uint32_t a4 = s[i + 4], a5 = s[i + 5], a6 = s[i + 6], a7 = s[i + 7];
            d[i] = a0; d[i + 1] = a1; d[i + 2] = a2; d[i + 3] = a3;
            d[i + 4] = a4; d[i + 5] = a5; d[i + 6] = a6; d[i + 7] = a7;
        }
        return;
    }
    memcpy(dst, src, valid);
    if (valid < PURRGO_FS_SECTOR_SIZE) memset(dst + valid, 0, PURRGO_FS_SECTOR_SIZE - valid);
}

/* ---- Интерфейс для fs_hal.c ---------------------------------------------- */

const uint8_t *purrgo_fs_cache_find(uint8_t slot, uint32_t sector)
{
    sector_cache_t *c = cache_active();
    const uint16_t i = cache_find(c, slot, sector);

    if (i == CACHE_NONE) return NULL;
    cache_touch(c, i);
    return cache_data(c, i);
}

const uint8_t *purrgo_fs_cache_put(uint8_t slot, uint32_t sector, const uint8_t *src, uint32_t valid)
{
    sector_cache_t *c = cache_active();
    uint16_t i = cache_find(c, slot, sector);

    if (i != CACHE_NONE) {
        cache_touch(c, i);
    } else {
        i = cache_insert(c, slot, sector);
        copy_sector_in(cache_data(c, i), src, valid);
    }
    return cache_data(c, i);
}

void purrgo_fs_cache_drop(uint8_t slot)
{
    cache_invalidate_slot(cache_active(), slot);
}
