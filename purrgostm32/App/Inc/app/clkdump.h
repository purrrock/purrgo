/*
 * Шаг 3.5e: дамп состояния тактирования перед входом в Stop 2 (диагностика, в логику не вмешивается).
 *
 * Включается флагом сборки -DPURRGO_DUMP_CLK=1 (по умолчанию 0: все вызовы пустые, кода нет).
 *
 * purrgo_clkdump_snapshot() вызывается прямо перед WFI (с запрещёнными прерываниями): только читает регистры в RAM,
 * ничего не включает и не печатает. purrgo_clkdump_report() вызывается из основного цикла после пробуждения: печатает
 * снимок в лог, если он первый или отличается от последнего напечатанного (чтобы не засорять лог и не будить UART
 * лишний раз).
 *
 * Что смотреть (правило 7 Plan.md): RCC_CR (HSION/HSIKERON/MSIKERON), CCIPR1..3 (источники kernel clock),
 * PWR_CR1/VOSR/SVMCR (режим питания, масштаб, мониторы PVD/AVM), *ENR (тактирование блоков, которые включил не наш код).
 */
#ifndef PURRGO_CLKDUMP_H
#define PURRGO_CLKDUMP_H

#ifndef PURRGO_DUMP_CLK
#define PURRGO_DUMP_CLK 0
#endif

#if PURRGO_DUMP_CLK
void purrgo_clkdump_snapshot(void);
void purrgo_clkdump_report(void);
#else
#define purrgo_clkdump_snapshot() ((void)0)
#define purrgo_clkdump_report()   ((void)0)
#endif

#endif /* PURRGO_CLKDUMP_H */
