/* file: purrgo/power_config.h
 * PurrGo: конфигурация измерения напряжения батареи и модуля ORing (определение источника 5 В).
 *
 * Выделено из hardware_config.h без изменения макросов и значений по умолчанию. Подключать
 * напрямую не нужно: purrgo/hardware_config.h включает этот файл.
 */

#ifndef PURRGO_POWER_CONFIG_H
#define PURRGO_POWER_CONFIG_H

/*
 * ============================================================================
 * Измерение напряжения батареи (PB1 = ADC1_IN16, метка V_MAIN_BAT)
 * ============================================================================
 *
 * Делитель из двух резисторов между плюсом батарейного отсека и GND, средняя
 * точка на PB1, конденсатор 100 нФ между PB1 и GND. Напряжение блока:
 *
 *   U_блока = U_PB1 * (R_TOP + R_BOTTOM) / R_BOTTOM * CAL / 1000
 *
 * R_TOP и R_BOTTOM - фактические сопротивления резисторов. CAL_PERMILLE - поправка в тысячных: сравнить U_блока в логе
 * (PURRGO_LOG_LEVEL >= 3) с мультиметром, CAL = 1000 * U_мультиметр / U_лога.
 *
 * При питании 5 В (источник PURRGO_POWER_SRC_EXTERNAL_5V: сигнал ORing или ручной
 * выбор в меню) батарея не измеряется: АЦП не опрашивается вообще, чтобы его
 * регулятор и VREFINT зря не включались (purrgo_battery_read(), purrgo/battery.h).
 */
#ifndef PURRGO_HW_BATT_DIV_R_TOP_OHM
#define PURRGO_HW_BATT_DIV_R_TOP_OHM     1004000u
#endif
#ifndef PURRGO_HW_BATT_DIV_R_BOTTOM_OHM
#define PURRGO_HW_BATT_DIV_R_BOTTOM_OHM  997000u
#endif
#ifndef PURRGO_HW_BATT_CAL_PERMILLE
#define PURRGO_HW_BATT_CAL_PERMILLE      1004u
#endif

/* Не чаще одного измерения за столько мс; между ними возвращается прошлое значение. */
#ifndef PURRGO_HW_BATT_PERIOD_MS
#define PURRGO_HW_BATT_PERIOD_MS         10000u
#endif

/*
 * ============================================================================
 * Модуль ORing LM66200 (WeAct) и определение питания 5 В (PA8, метка PWR_SRC)
 * ============================================================================
 *
 * Схема: VI1 = BAT+ (после SW1), VI2 = 5 В отдельного USB-C, VO = VIN TPS63802.
 * Вывод ST модуля (на PA8, вход без подтяжки, EXTI): высокий - работает вход VI1
 * (батареи), низкий - вход VI2 (5 В, горит синий светодиод модуля). Определение
 * включено по умолчанию (модуль установлен, PA8 подключён к ST). Если ST не подключён, вход
 * плавает и показывал бы случайный уровень (при «низком» ядро приняло бы питание за 5 В
 * и отключило бы контроль батарей): в такой сборке задать -DPURRGO_HW_ORING_PRESENT=0.
 *
 * Уровень ST - напряжение VI1, то есть до ~5,4 В у свежих Li-FeS2: вывод должен быть
 * 5V-tolerant (PA8 - FT_hv) и без внутренней подтяжки (подтяжка к VDD дала бы ток
 * в VDD при ST выше 3,3 В).
 */
#ifndef PURRGO_HW_ORING_PRESENT
#define PURRGO_HW_ORING_PRESENT          1
#endif

#endif /* PURRGO_POWER_CONFIG_H */
