/*
 * Платформенная часть файловой системы, которой нет в purrgo/fs_hal.h: парковка карты по простою (главный цикл) и связь
 * fs_hal.c с кэшем секторов fs_cache.c.
 */
#ifndef PURRGO_FS_PORT_H
#define PURRGO_FS_PORT_H

#include <stdbool.h>
#include <stdint.h>

#define PURRGO_FS_MAX_FILES    14U    /* FF_FS_LOCK = 14 открытых объектов (ffconf.h) */
#define PURRGO_FS_SECTOR_SIZE  512U

/* Через сколько мс простоя без открытых файлов и каталогов карта выключается; 0 - только purrgo_fs_idle_hint(). */
#ifndef PURRGO_FS_PARK_TIMEOUT_MS
#define PURRGO_FS_PARK_TIMEOUT_MS 30000U
#endif

/* Максимальный блок read-ahead, секторов. */
#ifndef PURRGO_FS_READ_AHEAD_MAX_SECTORS
#define PURRGO_FS_READ_AHEAD_MAX_SECTORS 8U
#endif

/* Встроенный кэш (статический RAM), секторов; степень двойки. Большой кэш в арене - purrgo_fs_cache_attach(). */
#ifndef PURRGO_FS_LRU_ENTRIES
#define PURRGO_FS_LRU_ENTRIES 64
#endif

/*
 * true (один раз), если после мягкой парковки оказалось, что карта другая или не отвечает: том сброшен, открытые файлы закрыты
 * принудительно. Главный цикл должен отпустить указатели на файлы (purrgo_map_shutdown()) и перерисовать экран.
 */
bool purrgo_fs_take_card_changed(void);

/*
 * Перед POWER OFF: закрыть оставшиеся открытые на запись файлы, размонтировать том и снять питание карты. Указатели на
 * открытые объекты после вызова недействительны; следующее обращение смонтирует карту заново.
 */
void purrgo_fs_unmount(void);

/*
 * Шаг 9.1.19: узел SD признан неисправным (purrgo/hw_health.h). purrgo_fs_node_disable(): том сбрасывается, открытые указатели
 * недействительны, питание снято, дальше карта не включается (fs_hal возвращает ошибки, как при отсутствии карты).
 * purrgo_fs_node_probe(): запрет снят, карта включена и том смонтирован (блокирует на десятки - сотни мс); true - карта
 * ответила, узел сообщил purrgo_hw_fault_clear(). После пробы карта выключается.
 */
void purrgo_fs_node_disable(void);
bool purrgo_fs_node_probe(void);
bool purrgo_fs_is_disabled(void);

/* Вызывать из главного цикла: выключить карту, если вышел срок простоя. */
void purrgo_fs_service(uint32_t now_ms);

/* Через сколько мс нужен purrgo_fs_service(); UINT32_MAX - ждать нечего. */
uint32_t purrgo_fs_next_ms(uint32_t now_ms);

/* Кэш секторов (fs_cache.c). slot - номер слота файла, sector - номер сектора внутри файла. */
const uint8_t *purrgo_fs_cache_find(uint8_t slot, uint32_t sector);
/* Положить сектор (valid байт, остаток нулями) и вернуть копию в кэше; уже лежащий не переписывается. */
const uint8_t *purrgo_fs_cache_put(uint8_t slot, uint32_t sector, const uint8_t *src, uint32_t valid);
void purrgo_fs_cache_drop(uint8_t slot);

#endif /* PURRGO_FS_PORT_H */
