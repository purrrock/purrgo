/*
 * Шаги 9.1.7-9.1.8: purrgo/display_hal.h на E-Ink HAT (drv/eink.c, библиотека epd4g). Перенесено из old-stm32-final:stm32/port/display/
 * display_stm32.c: тот же framebuffer и те же callbacks графического ядра.
 *
 * Обновления отложенные (контракт display_hal.h): display_refresh_region() только накапливает охватывающий прямоугольник,
 * display_flush() одним запросом отдаёт его драйверу (purrgo_eink_request_region()), а display_refresh() ставит полное
 * обновление и сбрасывает накопленное. Какое обновление выполнить (частичное, полное после лимита частичных, init после
 * сна HAT), решает драйвер.
 */
#include "purrgo/display_hal.h"

#include <string.h>

#include "purrgo/gfx_fb2bpp.h"
#include "purrgo/hardware_config.h"

#include "display_port.h"
#include "eink.h"
#include "epd4g.h"

#define FB_WIDTH  PURRGO_HW_DISPLAY_WIDTH_PX
#define FB_HEIGHT PURRGO_HW_DISPLAY_HEIGHT_PX
#define FB_BYTES  ((FB_WIDTH * FB_HEIGHT * PURRGO_HW_DISPLAY_BPP) / 8)

_Static_assert(FB_WIDTH == PURRGO_DISPLAY_WIDTH && FB_HEIGHT == PURRGO_DISPLAY_HEIGHT, "display size differs from display_port.h");
_Static_assert(FB_WIDTH == EPD4G_WIDTH && FB_HEIGHT == EPD4G_HEIGHT, "display size differs from epd4g");
_Static_assert(FB_BYTES == EPD4G_FB_BYTES, "framebuffer size differs from epd4g");

#define COLOR_WHITE 0x03U

static uint8_t s_fb[FB_BYTES];
static bool s_dirty;   /* с последнего display_flush() была запрошена область */
static int16_t s_dx0, s_dy0, s_dx1, s_dy1;   /* охватывающий прямоугольник запрошенных областей, границы включительно */

/* ------------------------------ framebuffer ------------------------------ */

void purrgo_display_init(void)
{
  gfx_fb2bpp_clear(s_fb, FB_WIDTH, FB_HEIGHT, COLOR_WHITE);
  s_dirty = false;
  purrgo_eink_init(s_fb);
}

const uint8_t *purrgo_display_framebuffer(void)
{
  return s_fb;
}

void purrgo_display_poll(void)
{
  purrgo_eink_poll();
}

bool purrgo_display_ready_for_render(void)
{
  return !purrgo_eink_data_busy();
}

/* ---------------------------- callbacks графики --------------------------- */

static void draw_pixel_cb(void *fb, int16_t x, int16_t y, gfx_color_t color)
{
  (void)fb;
  gfx_fb2bpp_set_pixel(s_fb, FB_WIDTH, FB_HEIGHT, x, y, (uint8_t)color);
}

static gfx_color_t read_pixel_cb(void *fb, int16_t x, int16_t y)
{
  (void)fb;
  return (gfx_color_t)gfx_fb2bpp_get_pixel(s_fb, FB_WIDTH, FB_HEIGHT, x, y);   /* вне экрана - чёрный (0) */
}

static void clear_cb(void *fb, gfx_color_t color)
{
  (void)fb;
  gfx_fb2bpp_clear(s_fb, FB_WIDTH, FB_HEIGHT, (uint8_t)color);
}

/* Быстрая заливка отрезка: целые байты - одним memset() (раскладка пикселей та же, что у draw_pixel_cb). */
static void fill_span_cb(void *fb, int16_t x0, int16_t x1, int16_t y, gfx_color_t color)
{
  (void)fb;
  gfx_fb2bpp_fill_span(s_fb, FB_WIDTH, FB_HEIGHT, x0, x1, y, (uint8_t)color);
}

bool purrgo_display_gfx_init(gfx_context_t *gfx)
{
  if (!gfx_init(gfx, FB_WIDTH, FB_HEIGHT, s_fb, draw_pixel_cb, read_pixel_cb))
  {
    return false;
  }
  gfx_set_clear_callback(gfx, clear_cb);
  gfx_set_fill_span_callback(gfx, fill_span_cb);
  gfx_set_direct_fb2bpp(gfx, true);   /* линии пишут в тот же 2-bpp буфер */
  return true;
}

/* ------------------------------ display_hal.h ----------------------------- */

void display_set_mode(display_mode_t mode)
{
  purrgo_eink_set_mode(mode);
}

void display_refresh(void)
{
  s_dirty = false;
  purrgo_eink_request_full();
}

void display_refresh_region(int16_t x, int16_t y, int16_t w, int16_t h)
{
  if (x < 0)
  {
    w = (int16_t)(w + x);
    x = 0;
  }
  if (y < 0)
  {
    h = (int16_t)(h + y);
    y = 0;
  }
  if (x + w > FB_WIDTH)
  {
    w = (int16_t)(FB_WIDTH - x);
  }
  if (y + h > FB_HEIGHT)
  {
    h = (int16_t)(FB_HEIGHT - y);
  }
  if (w <= 0 || h <= 0)
  {
    return;
  }

  const int16_t x1 = (int16_t)(x + w - 1);
  const int16_t y1 = (int16_t)(y + h - 1);

  if (!s_dirty)
  {
    s_dx0 = x;
    s_dy0 = y;
    s_dx1 = x1;
    s_dy1 = y1;
    s_dirty = true;
    return;
  }
  if (x < s_dx0)
  {
    s_dx0 = x;
  }
  if (y < s_dy0)
  {
    s_dy0 = y;
  }
  if (x1 > s_dx1)
  {
    s_dx1 = x1;
  }
  if (y1 > s_dy1)
  {
    s_dy1 = y1;
  }
}

void display_flush(void)
{
  if (!s_dirty)
  {
    return;
  }
  s_dirty = false;
  purrgo_eink_request_region(s_dx0, s_dy0, (int16_t)(s_dx1 - s_dx0 + 1), (int16_t)(s_dy1 - s_dy0 + 1));
}

void display_sleep(void)
{
  s_dirty = false;
  purrgo_eink_sleep();
}
