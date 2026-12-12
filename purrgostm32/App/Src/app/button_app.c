/*
 * Кнопки без приложения: события в лог. См. button_app.h.
 */
#include "button_app.h"

#include "buttons.h"
#include "log.h"

#define COMBO_ENABLED (PURRGO_STAGE9_BUTTON_TEST == 1)

void purrgo_button_app_init(void)
{
  purrgo_buttons_init();
  purrgo_log("Buttons: init, test mode %d", PURRGO_STAGE9_BUTTON_TEST);
}

void purrgo_button_app_poll(void)
{
  purrgo_btn_t ev;

  purrgo_buttons_service(COMBO_ENABLED);
  while (purrgo_buttons_get_event(&ev))
  {
    purrgo_log("BTN: %s", purrgo_buttons_event_name(ev));
  }
}

bool purrgo_button_app_busy(void)
{
  return purrgo_buttons_pending();
}

uint32_t purrgo_button_app_next_ms(void)
{
  return purrgo_buttons_next_ms(COMBO_ENABLED);
}
