#ifndef PURRGO_SOUND_PORT_H
#define PURRGO_SOUND_PORT_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Шаг 9.1.17: проигрыватель сигналов purrgo/sound.h на TIM16. TIM16 не работает в Stop 2: пока busy(), только Sleep.
 * Шаги сигнала двигает service() из главного цикла, поэтому на время сигнала кадры не считаются (app_main.c).
 */

void purrgo_sound_port_init(void);
void purrgo_sound_port_service(uint32_t now_ms);
bool purrgo_sound_port_busy(void);
uint32_t purrgo_sound_port_wait_ms(uint32_t now_ms);

#endif /* PURRGO_SOUND_PORT_H */
