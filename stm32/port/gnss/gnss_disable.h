#ifndef PURRGO_GNSS_DISABLE_H
#define PURRGO_GNSS_DISABLE_H

#include <stdbool.h>

/*
 * Запрет включения GNSS (hw_health.h: модуль признан неисправным). Пока запрет стоит,
 * purrgo_gnss_power_on() и перезапуски с профилем ничего не делают, поэтому ни выход из читалки, ни
 * режим трекера не включат неисправный модуль заново. Снимается пробой (node_control.c).
 */
void purrgo_gnss_set_disabled(bool disabled);
bool purrgo_gnss_is_disabled(void);

#endif /* PURRGO_GNSS_DISABLE_H */
