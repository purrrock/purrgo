/*
 * Пьезоизлучатель на TIM16 (PA6 = TIM16_CH1 = BUZZER_P, PB6 = TIM16_CH1N = BUZZER_N). Замеры тока: docs/power.md;
 * перенесено из старого проекта (old-stm32-final:stm32/port/sound/sound_stm32.c), без проигрывателя шагов: пока только тон заданной
 * длительности.
 *
 * Покой: оба вывода обычные выходы в Low (на излучателе 0 В, ток не течёт), TIM16 выключен и не тактируется. Звук:
 * purrgo_buzzer_beep() включает TIM16 (MX_TIM16_Init(): тактирование и AF14 на обоих выводах), играет тон, затем
 * останавливает каналы, выключает TIM16 (HAL_TIM_Base_DeInit: тактирование отключено) и возвращает выводы в Low. Пока звучит,
 * МК не спит (функция блокирующая, ожидание по таймбазе HAL), поэтому в Stop 2 TIM16 никогда не входит.
 *
 * MX_TIM16_Init() в main.c не вызывается (CubeMX: Do Not Generate Function Call): иначе TIM16 и выводы PA6, PB6 включились
 * бы при старте.
 */
#ifndef PURRGO_BUZZER_H
#define PURRGO_BUZZER_H

#include <stdbool.h>
#include <stdint.h>

/* Оба вывода - выход в Low, TIM16 выключен. Вызывается при старте (после сброса выводы в analog, CubeMX их не трогает). */
void purrgo_buzzer_init(void);

/*
 * Запустить тон без ожидания. Параметры те же, что у purrgo_buzzer_beep().
 * bridge = true включает CH1 и CH1N; false включает только CH1.
 * Повторный вызов заменяет предыдущий тон.
 */
bool purrgo_buzzer_tone_start(uint32_t freq_hz, uint8_t duty_pct, bool bridge);
void purrgo_buzzer_tone_stop(void);

/*
 * Тон freq_hz (200..20000 Гц) со скважностью duty_pct (1..99 %) на ms миллисекунд (1..10000), блокирующий.
 * bridge = true: мост, CH1 и комплементарный CH1N, на излучателе +-3.3 В; false: работает только PA6 (CH1), PB6 остаётся
 * Low, размах 3.3 В (вдвое меньше по напряжению, около -6 дБ). Возвращает false при неверных параметрах (звука нет).
 */
bool purrgo_buzzer_beep(uint32_t freq_hz, uint8_t duty_pct, uint32_t ms, bool bridge);

/* Одна строка в лог: режимы и уровни PA6, PB6 и состояние TIM16 (ожидается out/0, out/0, off). */
void purrgo_buzzer_log_pins(void);

#endif /* PURRGO_BUZZER_H */
