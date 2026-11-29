#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L     /* ftruncate(), fileno() */
#endif

#include "purrgo/fs_hal.h"

#include <errno.h>
#include <stdio.h>
#include <dirent.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

/*
 * PC-specific implementation of the opaque purrgo_dir_t object.
 *
 * The portable HAL exposes purrgo_dir_t without defining its contents.
 * On the PC we need to keep both:
 *
 *   1. DIR*  - native directory handle used by readdir()/closedir()
 *   2. path  - path of the opened directory
 *
 * The path is required because we do not rely on struct dirent::d_type.
 * Instead, stat() is used to determine whether an entry is a directory.
 */
struct purrgo_dir_s {
    DIR* dir;
    char path[PURRGO_FS_MAX_PATH];
};


purrgo_file_t* purrgo_fs_open(const char* filepath, fs_mode_t mode) {
    const char* c_mode = "wb";

    if (mode == FS_READ) {
        c_mode = "rb";
    } else if (mode == FS_WRITE_APPEND) {
        c_mode = "ab";
    }

    /*
     * FILE* is an operating-system/CRT-specific type.
     * The portable HAL exposes it as purrgo_file_t*.
     */
    return (purrgo_file_t*)fopen(filepath, c_mode);
}


uint32_t purrgo_fs_read(
    purrgo_file_t* file,
    uint8_t* buffer,
    uint32_t size
) {
    if (!file || !buffer) {
        return 0;
    }

    /*
     * fread() uses size_t, while the PurrGo HAL uses uint32_t.
     *
     * The explicit casts keep the HAL interface independent of the
     * host architecture. On a 64-bit PC size_t is typically 64-bit,
     * while the PurrGo HAL intentionally uses uint32_t.
     */
    return (uint32_t)fread(
        buffer,
        1,
        (size_t)size,
        (FILE*)file
    );
}


static bool s_write_no_space = false;

bool purrgo_fs_write_no_space(void) {
    return s_write_no_space;
}

uint32_t purrgo_fs_write(
    purrgo_file_t* file,
    const uint8_t* data,
    uint32_t size
) {
    s_write_no_space = false;
    if (!file || !data) {
        return 0;
    }

    errno = 0;
    const uint32_t written = (uint32_t)fwrite(
        data,
        1,
        (size_t)size,
        (FILE*)file
    );
    s_write_no_space = (written < size) && (errno == ENOSPC);
    return written;
}


/* На PC чтение уже буферизуется libc: подсказка read-ahead не нужна. */
void purrgo_fs_set_read_ahead(
    purrgo_file_t* file,
    uint8_t sectors
) {
    (void)file;
    (void)sectors;
}


void purrgo_fs_set_adaptive_read_ahead(
    purrgo_file_t* file,
    uint8_t max_sectors
) {
    (void)file;
    (void)max_sectors;
}


/* На PC своего кэша секторов нет (буферизует libc). */
size_t purrgo_fs_cache_bytes(uint32_t sectors) {
    (void)sectors;
    return 0u;
}

bool purrgo_fs_cache_attach(void* mem, size_t size, uint32_t sectors) {
    (void)mem;
    (void)size;
    (void)sectors;
    return false;
}

void purrgo_fs_cache_detach(void) {
}


bool purrgo_fs_seek(
    purrgo_file_t* file,
    uint32_t offset
) {
    if (!file) {
        return false;
    }

    return fseek(
        (FILE*)file,
        (long)offset,
        SEEK_SET
    ) == 0;
}


bool purrgo_fs_size(purrgo_file_t* file, uint32_t* size_out) {
    if (!file || !size_out) {
        return false;
    }

    FILE* f = (FILE*)file;
    const long pos = ftell(f);
    if (pos < 0 || fseek(f, 0, SEEK_END) != 0) {
        return false;
    }
    const long end = ftell(f);
    (void)fseek(f, pos, SEEK_SET);
    if (end < 0) {
        return false;
    }
    *size_out = (uint32_t)end;
    return true;
}


bool purrgo_fs_truncate(purrgo_file_t* file, uint32_t size) {
    uint32_t cur = 0;

    if (!file || !purrgo_fs_size(file, &cur) || size > cur) {
        return false;
    }

    FILE* f = (FILE*)file;
    if (fflush(f) != 0) {
        return false;
    }
#ifdef _WIN32
    if (_chsize_s(_fileno(f), (long long)size) != 0) {
        return false;
    }
#else
    if (ftruncate(fileno(f), (off_t)size) != 0) {
        return false;
    }
#endif
    return fseek(f, (long)size, SEEK_SET) == 0;
}


bool purrgo_fs_sync(purrgo_file_t* file) {
    if (!file) {
        return false;
    }
    return fflush((FILE*)file) == 0;
}


bool purrgo_fs_close(purrgo_file_t* file) {
    if (!file) {
        return false;
    }
    return fclose((FILE*)file) == 0;
}


bool purrgo_fs_replace(const char* src, const char* dst) {
    if (!src || !dst) {
        return false;
    }

    if (rename(src, dst) == 0) {
        return true;
    }

    /* На Windows rename() не заменяет существующий файл. */
    remove(dst);
    return rename(src, dst) == 0;
}


/* PC: питанием карты управлять нечем. */
void purrgo_fs_idle_hint(void) {
}

bool purrgo_fs_exists(const char* path) {
    struct stat st;
    return path != NULL && stat(path, &st) == 0;
}


/*
 * Open a directory.
 *
 * Unlike the previous implementation, we cannot simply cast DIR*
 * to purrgo_dir_t* because the PC implementation also needs to retain
 * the directory path for stat().
 */
purrgo_dir_t* purrgo_fs_opendir(const char* path) {
    if (!path) {
        return NULL;
    }

    DIR* system_dir = opendir(path);

    if (!system_dir) {
        return NULL;
    }

    /*
     * purrgo_dir_t is opaque in the public HAL.
     * Its actual definition is private to this PC implementation.
     */
    purrgo_dir_t* dir =
        (purrgo_dir_t*)malloc(sizeof(purrgo_dir_t));

    if (!dir) {
        closedir(system_dir);
        return NULL;
    }

    dir->dir = system_dir;

    /*
     * Store the directory path.
     *
     * This path will later be combined with the entry name and passed
     * to stat().
     */
    int written = snprintf(
        dir->path,
        sizeof(dir->path),
        "%s",
        path
    );

    /*
     * Do not keep a truncated path.
     */
    if (written < 0 ||
        (size_t)written >= sizeof(dir->path)) {

        closedir(system_dir);
        free(dir);

        return NULL;
    }

    return dir;
}


/*
 * Read one directory entry.
 *
 * IMPORTANT:
 *
 * We deliberately do NOT use:
 *
 *     ep->d_type
 *
 * because d_type is not guaranteed to be present in struct dirent
 * provided by every platform/toolchain.
 *
 * Instead, the complete path is constructed and stat() is used to
 * determine the actual filesystem object type.
 */
bool purrgo_fs_readdir(
    purrgo_dir_t* dir,
    purrgo_fs_dirent_t* dirent
) {
    if (!dir || !dir->dir || !dirent) {
        return false;
    }

    struct dirent* ep = readdir(dir->dir);

    /*
     * readdir() returns NULL when there are no more entries.
     */
    if (!ep) {
        return false;
    }

    /*
     * Copy the filesystem entry name into the platform-independent
     * PurrGo directory entry structure.
     *
     * We use snprintf to ensure the string is explicitly bounded
     * and always terminated with '\0', avoiding any manual null
     * termination risks associated with strncpy.
     */
    snprintf(
        dirent->name,
        sizeof(dirent->name),
        "%s",
        ep->d_name
    );


    /*
     * Build the complete path:
     *
     *     <opened directory>/<entry name>
     *
     * Example:
     *
     *     ./maps/frankfurt
     */
    char full_path[PURRGO_FS_MAX_PATH];

    int written = snprintf(
        full_path,
        sizeof(full_path),
        "%s/%s",
        dir->path,
        dirent->name
    );

    /*
     * If the complete path does not fit into the HAL buffer,
     * we cannot reliably determine its type.
     *
     * The entry itself is still returned to the caller, but it is
     * explicitly classified as not being a directory.
     */
    if (written < 0 ||
        (size_t)written >= sizeof(full_path)) {

        dirent->is_directory = false;

        return true;
    }


    /*
     * Determine the filesystem object type using stat().
     *
     * This replaces the non-portable ep->d_type access.
     */
    struct stat st;

    if (stat(full_path, &st) == 0) {
        dirent->is_directory = S_ISDIR(st.st_mode);
    } else {
        /*
         * stat() failed, so the object type could not be determined.
         *
         * Do not guess that it is a directory.
         */
        dirent->is_directory = false;
    }

    return true;
}


/*
 * Close a directory opened by purrgo_fs_opendir().
 */
void purrgo_fs_closedir(purrgo_dir_t* dir) {
    if (!dir) {
        return;
    }

    if (dir->dir) {
        closedir(dir->dir);
    }

    free(dir);
}
