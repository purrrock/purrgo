#ifndef FAKE_FS_H
#define FAKE_FS_H
#include <stdint.h>
typedef struct {
    int fail_write, fail_sync, fail_close, fail_replace;
    int fail_open_append, fail_open_all, fail_truncate;
    uint32_t partial_write_bytes;   /* однократная частичная запись, затем fail_write_next_full */
    int fail_write_next_full;
    int no_space;                   /* сбой записи (fail_write) - из-за нехватки места: purrgo_fs_write_no_space() */
} fake_fs_faults_t;
extern fake_fs_faults_t g_fault;
void fake_fs_reset(void);
void fake_fs_put(const char* name, const char* text);
void fake_fs_put_bin(const char* name, const uint8_t* data, uint32_t size);
const uint8_t* fake_fs_data(const char* name, uint32_t* size);
int fake_fs_open_handles(void);
int fake_fs_open_dirs(void);    /* 1, если каталог открыт и не закрыт */
int fake_fs_open_calls(void);   /* число вызовов purrgo_fs_open с момента fake_fs_reset() */
/* Журнал событий ФС: порядок открытий, закрытий и чтений (до 160 записей, сбрасывается fake_fs_reset()). */
void fake_fs_log_reset(void);
int fake_fs_log_count(void);
const char* fake_fs_log_at(int i);   /* "open <путь>", "close <файл>", "read <файл>" */
/* purrgo_fs_idle_hint(): число вызовов, число открытых файлов в последний вызов (-1 - не вызывалась). */
int fake_fs_idle_hint_calls(void);
int fake_fs_open_at_last_idle_hint(void);
void fake_fs_idle_hint_reset(void);
int fake_fs_sync_calls(void);   /* число вызовов purrgo_fs_sync с момента fake_fs_reset() */
/* Статистика чтения (сбрасывается fake_fs_reset() и fake_fs_reset_read_stats()). */
uint32_t fake_fs_read_calls(void);      /* число вызовов purrgo_fs_read */
uint32_t fake_fs_max_read_end(void);    /* наибольшая позиция файла, до которой дошло чтение */
void fake_fs_reset_read_stats(void);
uint8_t fake_fs_adaptive_read_ahead(const char* name);   /* значение purrgo_fs_set_adaptive_read_ahead() (0 - не задавалось) */
uint8_t fake_fs_read_ahead(const char* name);   /* значение purrgo_fs_set_read_ahead() для файла (0 - не задавалось) */
#endif
