/*
 * Звуковые сигналы PurrGO: неблокирующий проигрыватель на TIM16.
 * Между шагами и после сигнала оба вывода пьезоизлучателя находятся в Low.
 */
#include "sound_port.h"

#include "buzzer.h"
#include "main.h"

#include "purrgo/hardware_config.h"
#include "purrgo/logger.h"
#include "purrgo/sound.h"

#include <stddef.h>
#include <stdint.h>

typedef enum
{
  VOL_PAUSE = 0,
  VOL_LOUD,
  VOL_MID,
  VOL_QUIET,
  VOL_COUNT
} sound_vol_t;

typedef struct
{
  uint16_t ms;
  uint8_t vol;
} sound_step_t;

typedef struct
{
  const sound_step_t *steps;
  uint8_t count;
} sound_pattern_t;

#define STEP(ms_, vol_) { (uint16_t)(ms_), (uint8_t)(vol_) }
#define PATTERN(a_) { (a_), (uint8_t)(sizeof(a_) / sizeof((a_)[0])) }

static const sound_step_t k_error[] = {
  STEP(PURRGO_SOUND_ERROR_MS, VOL_LOUD)
};

static const sound_step_t k_arrived[] = {
  STEP(PURRGO_SOUND_ARRIVED_MS, VOL_LOUD),
  STEP(PURRGO_SOUND_ARRIVED_GAP_MS, VOL_PAUSE),
  STEP(PURRGO_SOUND_ARRIVED_MS, VOL_LOUD)
};

static const sound_step_t k_info[] = {
  STEP(PURRGO_SOUND_INFO_MS, VOL_MID)
};

static const sound_step_t k_click[] = {
  STEP(PURRGO_SOUND_CLICK_MS, VOL_QUIET)
};

/* Индекс уровня: LOW=0, HIGH=1. Индекс класса: LOUD=0, MID=1, QUIET=2. */
static const uint8_t k_duty[2][3] = {
  {
    PURRGO_SOUND_DUTY_LOUD_LOW_PCT,
    PURRGO_SOUND_DUTY_MID_LOW_PCT,
    PURRGO_SOUND_DUTY_QUIET_LOW_PCT
  },
  {
    PURRGO_SOUND_DUTY_LOUD_PCT,
    PURRGO_SOUND_DUTY_MID_PCT,
    PURRGO_SOUND_DUTY_QUIET_PCT
  }
};

static const sound_pattern_t k_patterns[PURRGO_SOUND_COUNT] = {
  [PURRGO_SOUND_CLICK] = PATTERN(k_click),
  [PURRGO_SOUND_INFO] = PATTERN(k_info),
  [PURRGO_SOUND_ARRIVED] = PATTERN(k_arrived),
  [PURRGO_SOUND_ERROR] = PATTERN(k_error)
};

static struct
{
  purrgo_sound_t sound;
  purrgo_sound_level_t level;
  uint8_t step;
  uint32_t step_end_ms;
  bool ready;
} s_snd;

static void sound_finish(void)
{
  purrgo_buzzer_tone_stop();
  s_snd.sound = PURRGO_SOUND_NONE;
}

static void sound_begin_step(uint32_t now_ms)
{
  const sound_pattern_t *pattern = &k_patterns[s_snd.sound];
  const sound_step_t *step = &pattern->steps[s_snd.step];

  s_snd.step_end_ms = now_ms + step->ms;

  if (step->vol == VOL_PAUSE)
  {
    purrgo_buzzer_tone_stop();
    return;
  }

  const uint32_t level_idx = (uint32_t)s_snd.level - 1U;
  const uint32_t vol_idx = (uint32_t)step->vol - 1U;
  const uint8_t duty = k_duty[level_idx][vol_idx];
  const bool bridge = (PURRGO_SOUND_LOW_SINGLE_ENDED == 0) ||
                      (s_snd.level == PURRGO_SOUND_LEVEL_HIGH);

  if (!purrgo_buzzer_tone_start(PURRGO_SOUND_FREQ_HZ, duty, bridge))
  {
    PURRGO_LOGE("Sound: failed to start TIM16 tone\r\n");
    sound_finish();
  }
}

void purrgo_sound_port_init(void)
{
  s_snd.sound = PURRGO_SOUND_NONE;
  s_snd.level = PURRGO_SOUND_LEVEL_OFF;
  s_snd.step = 0U;
  s_snd.step_end_ms = 0U;
  s_snd.ready = true;

  purrgo_buzzer_tone_stop();
  PURRGO_LOG("Sound: TIM16 player ready, tone %u Hz\r\n",
             (unsigned)PURRGO_SOUND_FREQ_HZ);
}

void purrgo_platform_sound_play(purrgo_sound_t sound, purrgo_sound_level_t level)
{
  if ((level != PURRGO_SOUND_LEVEL_LOW) &&
      (level != PURRGO_SOUND_LEVEL_HIGH))
  {
    return;
  }

  if (!s_snd.ready || (sound <= PURRGO_SOUND_NONE) ||
      (sound >= PURRGO_SOUND_COUNT))
  {
    return;
  }

  /*
   * Порядок purrgo_sound_t задаёт приоритет. Менее важный сигнал не прерывает
   * более важный; повтор того же сигнала не перезапускает его.
   */
  if ((s_snd.sound != PURRGO_SOUND_NONE) && (sound <= s_snd.sound))
  {
    return;
  }

  if (sound == PURRGO_SOUND_CLICK)
  {
    PURRGO_LOG_INPUT_MSG("Sound: %s (%s)\r\n",
                         purrgo_sound_name(sound),
                         purrgo_sound_level_name(level));
  }
  else
  {
    PURRGO_LOG("Sound: %s (%s)\r\n",
               purrgo_sound_name(sound),
               purrgo_sound_level_name(level));
  }

  s_snd.sound = sound;
  s_snd.level = level;
  s_snd.step = 0U;
  sound_begin_step(HAL_GetTick());

  /*
   * CLICK остаётся синхронным: после обработки кнопки может сразу начаться
   * долгая блокирующая операция, в которой service() не вызывается.
   */
  if ((sound == PURRGO_SOUND_CLICK) && (s_snd.sound != PURRGO_SOUND_NONE))
  {
    HAL_Delay(PURRGO_SOUND_CLICK_MS);
    sound_finish();
  }
}

void purrgo_platform_sound_stop(void)
{
  sound_finish();
}

void purrgo_sound_port_service(uint32_t now_ms)
{
  if (s_snd.sound == PURRGO_SOUND_NONE)
  {
    return;
  }

  if ((int32_t)(now_ms - s_snd.step_end_ms) < 0)
  {
    return;
  }

  const sound_pattern_t *pattern = &k_patterns[s_snd.sound];

  s_snd.step++;
  if (s_snd.step >= pattern->count)
  {
    sound_finish();
    return;
  }

  /*
   * Длительность следующего шага отсчитывается от фактического начала: после блокирующей операции (SD) пауза и
   * повторный тон двойного сигнала не должны схлопнуться в ноль.
   */
  sound_begin_step(now_ms);
}

bool purrgo_sound_port_busy(void)
{
  return s_snd.sound != PURRGO_SOUND_NONE;
}

uint32_t purrgo_sound_port_wait_ms(uint32_t now_ms)
{
  if (s_snd.sound == PURRGO_SOUND_NONE)
  {
    return UINT32_MAX;
  }

  const int32_t left = (int32_t)(s_snd.step_end_ms - now_ms);
  return (left <= 0) ? 0U : (uint32_t)left;
}
