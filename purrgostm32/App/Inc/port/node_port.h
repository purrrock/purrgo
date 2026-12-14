/*
 * Шаг 9.1.19: отказы узлов (SD, GNSS, дисплей) на STM32. Реализация purrgo_platform_node_disable/probe для ядра
 * (purrgo/hw_health.h) - port/node_control.c; драйверы сообщают о сбоях через purrgo_hw_fault() и purrgo_hw_fault_clear().
 *
 * Имитация отказа для проверки на плате (только для 9.1.19, уходит в 9.1.20): -DPURRGO_STAGE9_FAULT_INJECT=N, N - сумма
 *   1  SD: каждое обращение к карте - сбой питания/инициализации (карта «есть», но не отвечает);
 *   2  GNSS: байты модуля до ядра не доходят (как оборванные линии: через 10 с сбой, через 2 минуты узел отключён);
 *   4  дисплей: каждая операция панели возвращает ошибку;
 *   8  главный цикл зависает через PURRGO_FAULT_INJECT_HANG_S секунд работы (IWDG, boot_guard).
 * По умолчанию 0: кода нет.
 */
#ifndef PURRGO_NODE_PORT_H
#define PURRGO_NODE_PORT_H

#ifndef PURRGO_STAGE9_FAULT_INJECT
#define PURRGO_STAGE9_FAULT_INJECT 0
#endif

#define PURRGO_FAULT_INJECT_SD      1
#define PURRGO_FAULT_INJECT_GNSS    2
#define PURRGO_FAULT_INJECT_DISPLAY 4
#define PURRGO_FAULT_INJECT_HANG    8

/* Через сколько секунд работы зависает главный цикл при PURRGO_FAULT_INJECT_HANG. */
#ifndef PURRGO_FAULT_INJECT_HANG_S
#define PURRGO_FAULT_INJECT_HANG_S 20
#endif

#endif /* PURRGO_NODE_PORT_H */
