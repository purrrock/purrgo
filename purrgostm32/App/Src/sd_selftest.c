/*
 * Шаг 5.2: проверка карты. См. sd_drv.h (PURRGO_STAGE5_SD_TEST).
 */
#include "sd_drv.h"

#if PURRGO_STAGE5_SD_TEST

#include "ff.h"
#include "log.h"
#include "main.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST_FILE "0:/PG_STEP52.TXT"

static FATFS s_fs;
static FIL s_file;

/* Читает файл целиком (не более size-1 байт) в buf. Возвращает FRESULT; *n - прочитано. */
static FRESULT read_file(char *buf, UINT size, UINT *n)
{
  *n = 0U;
  FRESULT fr = f_open(&s_file, TEST_FILE, FA_READ);
  if (fr != FR_OK)
  {
    return fr;
  }
  fr = f_read(&s_file, buf, size - 1U, n);
  const FRESULT fc = f_close(&s_file);
  buf[*n] = '\0';
  return (fr != FR_OK) ? fr : fc;
}

void purrgo_sd_selftest(void)
{
  char prev[64];
  char now[64];
  char back[64];
  UINT n = 0U;
  unsigned long run = 0UL;

  const uint32_t t0 = HAL_GetTick();
  if (!purrgo_sd_power_on())
  {
    purrgo_log("SD test: power on / init FAILED (%lu ms)", (unsigned long)(HAL_GetTick() - t0));
    purrgo_sd_log_pins();
    return;
  }
  const uint32_t t_on = HAL_GetTick();
  purrgo_log("SD test: card ready in %lu ms, Detect_SD=%d", (unsigned long)(t_on - t0), purrgo_sd_detect_level());

  FRESULT fr = f_mount(&s_fs, "0:", 1);
  if (fr != FR_OK)
  {
    purrgo_log("SD test: f_mount FAILED fr=%d", (int)fr);
    goto off;
  }
  const uint32_t t_mnt = HAL_GetTick();

  /* Файл с прошлого запуска: доказывает, что читается именно карта, а счётчик растёт между перезапусками. */
  fr = read_file(prev, sizeof prev, &n);
  if (fr == FR_OK)
  {
    const char *p = strstr(prev, "run=");
    run = (p != NULL) ? strtoul(p + 4, NULL, 10) : 0UL;
    prev[strcspn(prev, "\r\n")] = '\0';
    purrgo_log("SD test: previous file: \"%s\"", prev);
  }
  else
  {
    purrgo_log("SD test: no previous file (fr=%d)", (int)fr);
  }
  const uint32_t t_rd1 = HAL_GetTick();

  int len = snprintf(now, sizeof now, "PurrGO step 5.2 run=%lu\r\n", run + 1UL);
  UINT bw = 0U;
  fr = f_open(&s_file, TEST_FILE, FA_CREATE_ALWAYS | FA_WRITE);
  if (fr == FR_OK)
  {
    fr = f_write(&s_file, now, (UINT)len, &bw);
    const FRESULT fc = f_close(&s_file);   /* f_close записывает данные и каталог на карту */
    if (fr == FR_OK)
    {
      fr = fc;
    }
  }
  if ((fr != FR_OK) || (bw != (UINT)len))
  {
    purrgo_log("SD test: write FAILED fr=%d written=%u of %d", (int)fr, (unsigned)bw, len);
    goto unmount;
  }
  const uint32_t t_wr = HAL_GetTick();

  fr = read_file(back, sizeof back, &n);
  if ((fr != FR_OK) || (n != (UINT)len) || (memcmp(back, now, (size_t)len) != 0))
  {
    purrgo_log("SD test: readback MISMATCH fr=%d n=%u expected=%d", (int)fr, (unsigned)n, len);
  }
  else
  {
    purrgo_log("SD test: write+readback OK, run=%lu (mount %lu, read %lu, write %lu, readback %lu ms)", run + 1UL,
               (unsigned long)(t_mnt - t_on), (unsigned long)(t_rd1 - t_mnt), (unsigned long)(t_wr - t_rd1),
               (unsigned long)(HAL_GetTick() - t_wr));
  }

unmount:
  (void)f_mount(NULL, "0:", 0);
off:
  {
    const uint32_t t_off = HAL_GetTick();
    purrgo_sd_power_off();
    purrgo_log("SD test: card off (%lu ms), total %lu ms", (unsigned long)(HAL_GetTick() - t_off),
               (unsigned long)(HAL_GetTick() - t0));
  }
  purrgo_sd_log_pins();
}

#endif /* PURRGO_STAGE5_SD_TEST */
