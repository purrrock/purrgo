/*
 * Шаги 9.1.4 и 9.1.5: проверка файловой системы ядра на плате (диагностика, по умолчанию выключена).
 *
 * -DPURRGO_STAGE9_FS_TEST=1: один раз при старте через интерфейс purrgo/fs_hal.h
 *   1. читается 0:/PURRGO/PURRGO.CFG (размер, первая строка, совпадение чтения "целиком" и "с перемоткой");
 *   2. перечисляется каталог MAPS (до 16 имён), первый файл читается 64 КБ блоками по 4 КБ со скоростью в лог;
 *   3. проверяются exists() для существующего и несуществующего пути, open() несуществующего файла;
 *   4. purrgo_fs_idle_hint(): карта выключается, в лог режимы выводов SD.
 *
 * =2 (шаг 9.1.5, ПИШЕТ на карту): то же и перед выключением карты
 *   5. PURRGO.CFG: загрузка, сохранение, повторная загрузка (значения совпадают, .TMP не остаётся);
 *   6. 0:/PURRGO/FSTEST.TXT: счётчик запусков (create, sync, replace), дозапись, truncate, сверка содержимого;
 *   7. лог на SD: 0:/PURRGO/LOGS/LOG.TXT (прошлый - в LOG.OLD), 20 строк, закрытие.
 * Пункт 7 и режим 3 работают только в сборке Debug (PURRGO_SD_LOG).
 * =3: как 2, но лог на SD остаётся включённым и пишется из главного цикла (карта при этом запитана).
 * Сборка: cmake --preset Release "-DCMAKE_C_FLAGS=-DPURRGO_STAGE9_FS_TEST=2"
 * Убрать вместе с остальными проверками в шаге 9.1.19.
 */
#ifndef PURRGO_FS_SELFTEST_H
#define PURRGO_FS_SELFTEST_H

#ifndef PURRGO_STAGE9_FS_TEST
#define PURRGO_STAGE9_FS_TEST 0
#endif

#if PURRGO_STAGE9_FS_TEST
void purrgo_fs_selftest(void);
#else
#define purrgo_fs_selftest() ((void)0)
#endif

#endif /* PURRGO_FS_SELFTEST_H */
