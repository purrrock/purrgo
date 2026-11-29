/*
 * Тестовая ФС в памяти с внедрением сбоев (замена платформенного fs_hal).
 */
#include "purrgo/fs_hal.h"
#include "fake_fs.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

struct purrgo_file_s { int idx; uint32_t pos; };
struct purrgo_dir_s  { char prefix[320]; int next; int used; };
static struct purrgo_dir_s fdir;

typedef struct { char name[320]; uint8_t* data; uint32_t size; int used; uint8_t read_ahead; uint8_t adaptive_ra; } ffile_t;
static ffile_t files[32];
#define FAKE_HANDLES 16   /* карта со всеми слоями держит открытыми 12 файлов */
static struct purrgo_file_s handles[FAKE_HANDLES];
static int handle_used[FAKE_HANDLES];

fake_fs_faults_t g_fault;
static int open_calls;
static uint32_t read_calls;
static uint32_t max_read_end;
static int sync_calls;
static int g_idle_hints;
static int g_open_at_last_hint = -1;
int fake_fs_open_calls(void) { return open_calls; }

/* Журнал событий: "open <путь>" (каждый вызов, в том числе неудачный), "close <файл>", "read <файл>". */
#define EV_MAX 160
#define EV_LEN 96
static char ev_log[EV_MAX][EV_LEN];
static int ev_count;
static void ev_add(const char* kind, const char* name) {
    if (ev_count < EV_MAX) { snprintf(ev_log[ev_count++], EV_LEN, "%s %s", kind, name); }
}
void fake_fs_log_reset(void) { ev_count = 0; }
int fake_fs_log_count(void) { return ev_count; }
const char* fake_fs_log_at(int i) { return (i >= 0 && i < ev_count) ? ev_log[i] : ""; }

void fake_fs_reset(void) {
    for (int i = 0; i < 32; i++) { free(files[i].data); }
    memset(files, 0, sizeof(files));
    memset(handle_used, 0, sizeof(handle_used));
    memset(&g_fault, 0, sizeof(g_fault));
    open_calls = 0;
    ev_count = 0;
    sync_calls = 0;
    read_calls = 0;
    max_read_end = 0;
    g_idle_hints = 0;
    g_open_at_last_hint = -1;
}

uint32_t fake_fs_read_calls(void) { return read_calls; }
uint32_t fake_fs_max_read_end(void) { return max_read_end; }
void fake_fs_reset_read_stats(void) { read_calls = 0; max_read_end = 0; }

static int find(const char* n) {
    for (int i = 0; i < 32; i++) if (files[i].used && !strcmp(files[i].name, n)) return i;
    return -1;
}

const uint8_t* fake_fs_data(const char* n, uint32_t* size) {
    int i = find(n); if (i < 0) return NULL; *size = files[i].size; return files[i].data;
}
int fake_fs_open_handles(void) { int c = 0; for (int i = 0; i < FAKE_HANDLES; i++) c += handle_used[i]; return c; }

void fake_fs_put(const char* n, const char* text) {
    int i = find(n);
    if (i < 0) { for (i = 0; i < 32 && files[i].used; i++); }
    free(files[i].data);
    snprintf(files[i].name, sizeof(files[i].name), "%s", n);
    files[i].size = (uint32_t)strlen(text);
    files[i].data = malloc(files[i].size + 1);
    memcpy(files[i].data, text, files[i].size + 1);
    files[i].used = 1; files[i].read_ahead = 0; files[i].adaptive_ra = 0;
}

void fake_fs_put_bin(const char* n, const uint8_t* d, uint32_t size) {
    int i = find(n);
    if (i < 0) { for (i = 0; i < 32 && files[i].used; i++); }
    free(files[i].data);
    snprintf(files[i].name, sizeof(files[i].name), "%s", n);
    files[i].size = size;
    files[i].data = malloc(size + 1u);
    if (size) { memcpy(files[i].data, d, size); }
    files[i].data[size] = 0;
    files[i].used = 1; files[i].read_ahead = 0; files[i].adaptive_ra = 0;
}

purrgo_file_t* purrgo_fs_open(const char* p, fs_mode_t m) {
    open_calls++;
    ev_add("open", p);
    if (g_fault.fail_open_append && m == FS_WRITE_APPEND) return NULL;
    if (g_fault.fail_open_all) return NULL;
    int i = find(p);
    if (m == FS_READ && i < 0) return NULL;
    if (i < 0 || m == FS_WRITE_CREATE) {
        if (i < 0) { for (i = 0; i < 32 && files[i].used; i++); }
        free(files[i].data);
        snprintf(files[i].name, sizeof(files[i].name), "%s", p);
        files[i].data = malloc(1); files[i].size = 0; files[i].used = 1;
    }
    for (int h = 0; h < FAKE_HANDLES; h++) if (!handle_used[h]) {
        handle_used[h] = 1; handles[h].idx = i;
        handles[h].pos = (m == FS_WRITE_APPEND) ? files[i].size : 0;
        return &handles[h];
    }
    return NULL;
}
static int s_last_write_no_space;
bool purrgo_fs_write_no_space(void) { return s_last_write_no_space != 0; }
uint32_t purrgo_fs_write(purrgo_file_t* f, const uint8_t* d, uint32_t n) {
    ffile_t* ff = &files[f->idx];
    s_last_write_no_space = 0;
    if (g_fault.fail_write) { s_last_write_no_space = g_fault.no_space; return 0; }
    if (g_fault.partial_write_bytes) { if (n > g_fault.partial_write_bytes) n = g_fault.partial_write_bytes; g_fault.partial_write_bytes = 0; g_fault.fail_write = 1; }
    ff->data = realloc(ff->data, f->pos + n + 1);
    memcpy(ff->data + f->pos, d, n); f->pos += n;
    if (f->pos > ff->size) ff->size = f->pos;
    ff->data[ff->size] = 0;     /* data всегда с запасным нулём: тесты читают как строку */
    return n;
}
uint32_t purrgo_fs_read(purrgo_file_t* f, uint8_t* b, uint32_t n) {
    ffile_t* ff = &files[f->idx];
    read_calls++;
    ev_add("read", ff->name);
    if (f->pos >= ff->size) return 0;
    if (n > ff->size - f->pos) n = ff->size - f->pos;
    memcpy(b, ff->data + f->pos, n); f->pos += n;
    if (f->pos > max_read_end) max_read_end = f->pos;
    return n;
}
bool purrgo_fs_seek(purrgo_file_t* f, uint32_t o) { f->pos = o; return true; }
bool purrgo_fs_size(purrgo_file_t* f, uint32_t* out) { *out = files[f->idx].size; return true; }
bool purrgo_fs_truncate(purrgo_file_t* f, uint32_t size) {
    ffile_t* ff = &files[f->idx];
    if (g_fault.fail_truncate || size > ff->size) return false;
    ff->size = size; ff->data[size] = 0; f->pos = size;
    return true;
}
void purrgo_fs_set_read_ahead(purrgo_file_t* f, uint8_t sectors) { files[f->idx].read_ahead = sectors; }
void purrgo_fs_set_adaptive_read_ahead(purrgo_file_t* f, uint8_t max_sectors) { files[f->idx].adaptive_ra = max_sectors; }
uint8_t fake_fs_adaptive_read_ahead(const char* name) { int i = find(name); return i < 0 ? 0 : files[i].adaptive_ra; }
size_t purrgo_fs_cache_bytes(uint32_t sectors) { (void)sectors; return 0u; }
bool purrgo_fs_cache_attach(void* mem, size_t size, uint32_t sectors) { (void)mem; (void)size; (void)sectors; return false; }
void purrgo_fs_cache_detach(void) { }
uint8_t fake_fs_read_ahead(const char* name) { int i = find(name); return i < 0 ? 0 : files[i].read_ahead; }
bool purrgo_fs_sync(purrgo_file_t* f) { (void)f; sync_calls++; return !g_fault.fail_sync; }
int fake_fs_sync_calls(void) { return sync_calls; }
bool purrgo_fs_close(purrgo_file_t* f) {
    ev_add("close", files[f->idx].name);
    handle_used[f - handles] = 0;
    return !g_fault.fail_close;
}
bool purrgo_fs_replace(const char* s, const char* d) {
    if (g_fault.fail_replace) return false;
    int i = find(s); if (i < 0) return false;
    int j = find(d);
    if (j >= 0) { free(files[j].data); files[j].used = 0; files[j].data = NULL; }
    snprintf(files[i].name, sizeof(files[i].name), "%s", d);
    return true;
}
bool purrgo_fs_exists(const char* p) { return find(p) >= 0; }
/* Подсказка "карта не нужна": тест считает вызовы и число открытых файлов в этот момент. */
void purrgo_fs_idle_hint(void) { g_idle_hints++; g_open_at_last_hint = fake_fs_open_handles(); }
int fake_fs_idle_hint_calls(void) { return g_idle_hints; }
int fake_fs_open_at_last_idle_hint(void) { return g_open_at_last_hint; }
void fake_fs_idle_hint_reset(void) { g_idle_hints = 0; g_open_at_last_hint = -1; }
/* Каталог = файлы с именем "<путь>/<имя>" (без вложенных); подкаталогов нет. */
purrgo_dir_t* purrgo_fs_opendir(const char* p) {
    if (fdir.used) return NULL;
    snprintf(fdir.prefix, sizeof(fdir.prefix), "%s/", p);
    fdir.next = 0; fdir.used = 1;
    return &fdir;
}
bool purrgo_fs_readdir(purrgo_dir_t* d, purrgo_fs_dirent_t* e) {
    size_t pl = strlen(d->prefix);
    while (d->next < 32) {
        ffile_t* f = &files[d->next++];
        if (f->used && !strncmp(f->name, d->prefix, pl) && !strchr(f->name + pl, '/')) {
            snprintf(e->name, sizeof(e->name), "%s", f->name + pl);
            e->is_directory = false;
            return true;
        }
    }
    return false;
}
void purrgo_fs_closedir(purrgo_dir_t* d) { d->used = 0; }
int fake_fs_open_dirs(void) { return fdir.used; }
const char* purrgo_fs_get_config_path(void) { return "PURRGO.CFG"; }
const char* purrgo_fs_get_maps_path(void) { return "maps"; }
const char* purrgo_fs_get_tracks_path(void) { return "TRACKS"; }
const char* purrgo_fs_get_routes_path(void) { return "routes"; }
const char* purrgo_fs_get_waypts_path(void) { return "waypts"; }
const char* purrgo_fs_get_books_path(void) { return "books"; }
