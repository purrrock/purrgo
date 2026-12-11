/*
 * Платформенная часть дисплея, которой нет в purrgo/display_hal.h (шаг 9.1.7): владелец framebuffer и связь с графическим
 * ядром. Реализация - App/Src/port/display_hal.c, драйвер панели - drv/eink.h.
 *
 * Framebuffer один: 176 x 264, 2 бита на пиксель, 4 пикселя в байте, первый - в старших битах (0 чёрный, 1 тёмно-серый,
 * 2 светло-серый, 3 белый). Формат совпадает с буфером epd4g и с purrgo/gfx_fb2bpp.h, поэтому в панель он уходит как есть
 * (в режиме 1 bit библиотека сама сворачивает его по порогу: белый -> белый, остальное -> чёрный).
 */
#ifndef PURRGO_DISPLAY_PORT_H
#define PURRGO_DISPLAY_PORT_H

#include <stdbool.h>
#include <stdint.h>

#include "purrgo/gfx_renderer.h"

#define PURRGO_DISPLAY_WIDTH  176
#define PURRGO_DISPLAY_HEIGHT 264

/* Белый кадр в framebuffer, драйвер панели получает его адрес. Панель и линии HAT не трогаются. Вызывать один раз при старте. */
void purrgo_display_init(void);

/* Привязать графический контекст ядра к framebuffer (callbacks очистки, заливки отрезка, прямая запись линий). */
bool purrgo_display_gfx_init(gfx_context_t *gfx);

/* Продвинуть драйвер панели (purrgo_eink_poll()). Вызывать на каждом проходе главного цикла. */
void purrgo_display_poll(void);

/* false, пока драйвер читает framebuffer: рисовать в него в это время нельзя. */
bool purrgo_display_ready_for_render(void);

const uint8_t *purrgo_display_framebuffer(void);

#endif /* PURRGO_DISPLAY_PORT_H */
