/*
 * Шаг 9.1.5: метка времени файлов FatFs (FF_FS_NORTC = 0) по времени ядра.
 *
 * Часов в приборе нет. Берётся оценка purrgo/utc_hint.h: время приёмника в этом сеансе плюс прошедшее с тех пор, а до
 * первого решения - время из PURRGO.CFG (LAST_UTC): метка не раньше последней известной, но может отставать. Если не
 * известно ничего - 01.01.2026 00:00:00, чтобы метка FAT оставалась корректной. Метки в UTC (как в старом проекте).
 */
#include "ff.h"

#include "purrgo/purrgo_time.h"
#include "purrgo/utc_hint.h"

#include <stdint.h>

DWORD get_fattime(void)
{
  uint32_t epoch = 0U;
  uint8_t year = 26U, month = 1U, day = 1U, hour = 0U, minute = 0U, second = 0U;

  if (!purrgo_utc_hint_estimate(&epoch) ||
      !purrgo_time_epoch_to_datetime(epoch, &year, &month, &day, &hour, &minute, &second))
  {
    year = 26U;
    month = 1U;
    day = 1U;
    hour = 0U;
    minute = 0U;
    second = 0U;
  }
  /* FAT считает годы от 1980, purrgo_time - от 2000. */
  return ((DWORD)(20U + year) << 25) | ((DWORD)month << 21) | ((DWORD)day << 16) | ((DWORD)hour << 11) |
         ((DWORD)minute << 5) | ((DWORD)(second / 2U));
}
