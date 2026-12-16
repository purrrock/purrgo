# purrgostm32: прошивка PurrGO для STM32U585

Основная прошивка устройства (WeAct STM32U585CIU6 + Waveshare 2.7" e-Paper HAT + GNSS G10A-F30 + microSD). Проект собран
с нуля в STM32CubeMX ради снижения тока простоя (пол платы 0.26-0.27 мА достигнут и держится, подробности и выводы:
[`docs/power.md`](../docs/power.md)). Заменил прежнюю прошивку `stm32/` (тег `old-stm32-final`). Общее с PC-эмулятором ядро
`src/core` подключается через `add_subdirectory(../src/core)`.

## Сборка

Нужны `arm-none-eabi-gcc` и Ninja.

```sh
cd purrgostm32
cmake --preset Release          # или Debug; -DPURRGO_WERROR=ON превращает предупреждения проекта в ошибки
cmake --build --preset Release
```

Результат - `build/<пресет>/purrgostm32.elf`. Размеры в версии на 16.12.2026: Release ROM 213184 Б, RAM 741064 Б (из 768 КБ),
SRAM4 2112 Б; Debug ROM 362312 Б. Host-тесты драйверов и портов: `bash tests/run.sh` (нужны `dosfstools` и `mtools`).

Параметры сборки (CMake-опция или `-DCMAKE_C_FLAGS="-D..."`, полный список - [`docs/development.md`](../docs/development.md)):
`PURRGO_LOG_LEVEL` (0..4; Release по умолчанию 1), `PURRGO_WERROR`, `PURRGO_FRAME_PROFILE=1` (строка в лог после каждого кадра:
время счёта, счётчики `fs_hal`, стек), `PURRGO_IWDG_TIMEOUT_S` (0 - IWDG не запускать, для отладки с остановкой),
`PURRGO_APP_GNSS=0` (не включать GNSS при старте), `PURRGO_SUPPLY_PVD=0`, `PURRGO_GNSS_FIX_LOG` (строка `GNSS FIX: ...` на появление
фикса на любом уровне лога, по умолчанию 1).

## Структура

```text
purrgostm32/
├── purrgostm32.ioc, Core/, Drivers/, Middlewares/FatFs   # CubeMX и сторонний код (не править руками; свой код - в USER CODE)
├── STM32U585xx_{FLASH,RAM,PURRGO}.ld                     # PURRGO: .sram4 для LPDMA1, _Min_Stack_Size 16 КБ
├── App/Src/drv/    # драйверы с замеренным током: log, timebase (LPTIM1), clock, batt_adc, buttons + key_logic, buzzer,
│                   # eink + hat_power, sd_drv + sd_spi, gnss_power + gnss_session + gnss_link, watchdog, reset_guard, stackmon
├── App/Src/port/   # реализации интерфейсов ядра include/purrgo/*.h: fs_hal + fs_cache, display_hal, gnss_io, power, sound,
│                   # logger, system_time, fattime, node_control
├── App/Src/app/    # app_main.c: init, poll, сон (Stop 2 / Sleep) на ближайший срок
├── tests/          # host-тесты: key_logic, gnss_link, gnss_session, fs_hal (настоящий FatFs на образе FAT16); run.sh
├── Curr_measure.txt # журнал замеров тока по шагам (хэш коммита, флаги, что подключено, ток)
└── 9.1.17.log      # лог проверки засыпания GNSS (шаг 9.1.18)
```

Раскладка: драйвер не знает про ядро, порт реализует интерфейс ядра поверх драйверов, `app_main` связывает их с `purrgo_app_init/tick`.

## Настройки CubeMX, которые нельзя менять без замера тока

- **Timebase Source (SYS) = SysTick**, LPTIM1 в CubeMX не включается: `drv/timebase.c` переопределяет `HAL_InitTick()`,
  `HAL_GetTick()`, `HAL_SuspendTick()`/`HAL_ResumeTick()`. Если выбрать TIMx, CubeMX сгенерирует конфликтующую `HAL_InitTick()`,
  если включить LPTIM1, второй `LPTIM1_IRQHandler`. Если в RCC когда-нибудь включат LSI, оставить `LSI Div = 1`.
- **Источник тактирования ADC/DAC = HCLK** (CubeMX по умолчанию ставит HSI16: +0.16 мА в Stop 2). Для любого нового блока проверять
  вкладку Clock Configuration (правила в [`docs/power.md`](../docs/power.md), п. 6).
- **IWDG и TIM16: Do Not Generate Function Call**, `MX_IWDG_Init()`/`MX_TIM16_Init()` не вызываются (запускает драйвер).
- EXTI кнопок K1..K4 настроены в CubeMX; обработчики прерываний и отказов (в том числе для `reset_guard`) лежат в блоках
  `USER CODE` файла `stm32u5xx_it.c`.
- Выводы: `GNSS_PWR` (PB5), `GNSS_EN` (PB0), `SD_PWR` (PA4), `EINK_CS/DC/RST/BUSY`, SPI1 (HAT), SPI2 (SD), LPUART1 + LPDMA1
  (GNSS); распиновка - [`PurrGO_STM32U585_PINOUT.md`](../PurrGO_STM32U585_PINOUT.md).
- Стек и куча: арена ядра `PURRGO_ARENA_BYTES` = 512 КБ в `.bss`, от конца `.bss` до вершины стека остаётся около 60 КБ,
  `_Min_Stack_Size` = 16 КБ (линковка не пройдёт, если арена вырастет и стеку не останется 16 КБ); замер `stack used` на самых тяжёлых
  кадрах 3780 Б. SRAM4 (16 КБ) - только кольцо GNSS (LPDMA1 видит только SRAM4).
- После каждой регенерации смотреть `git diff` сгенерированного кода до замера тока.

## Что важно знать о реализации

- **Главный цикл** (`app/app_main.c` + `Core/Src/main.c`): `poll` вызывает `purrgo_app_tick()`, разбирает кнопки, считает кадр
  (на 80 МГц, `purrgo_clock_fast()` только вокруг `purrgo_app_ui_render()`), если `purrgo_app_ui_needs_render()` и дисплей не
  читает framebuffer. Сон выбирает `main.c`: Stop 2 (если `purrgo_app_deep_sleep_allowed()` и дисплею от цикла нужно не
  раньше `PURRGO_APP_STOP2_MIN_MS` = 5 мс), иначе Sleep; будильник - ближайший из сроков кнопок (debounce, LONG), тика ядра
  (`PURRGO_APP_TICK_MS` = 5 с, при занятом ядре `PURRGO_APP_BUSY_POLL_MS` = 20 мс), дисплея, SD, IWDG. Пока GNSS включён, цикл
  просыпается не реже 250 мс.
- **Кнопки:** EXTI кладёт в кольцо (32) уровни всех кнопок с меткой `HAL_GetTick()`, главный цикл разбирает кольцо по меткам
  (нажатие во время долгого кадра не теряется). Логика без железа в `key_logic.c`: debounce 20 мс, SHORT, LONG 500 мс, очередь 16,
  комбинация K1 затем K4 в режиме трекера выдаётся сразу по K4, если K1 нажата не более `PURRGO_BTN_COMBO_SEQ_MS` = 1000 мс
  назад или ещё удерживается (K2/K3 между ними отменяют). Опроса по таймеру нет; будильник ставится только на срок
  debounce или LONG. Вспышки светодиода на нажатие нет (блокировала цикл на 50 мс).
- **Дисплей** (`drv/eink.c`, `port/display_hal.c`): очередь одного обновления, режимы 1 bit и 4 gray, автозамена на полное после
  10 частичных (логика epd4g), сон линий HAT через `PURRGO_EINK_SLEEP_AFTER_MS`, отказ панели - `PURRGO_EINK_MAX_FAILURES` = 6
  повторов, принудительное выключение аналога после обрывов. См. [`docs/eink.md`](../docs/eink.md).
- **Узлы и отказы** (`port/node_control.c`, [`docs/fault-handling.md`](../docs/fault-handling.md)): решение об отказе принимает ядро
  (`hw_health`), платформа сообщает `purrgo_hw_fault()`/`_clear()` и умеет отключать и пробовать узлы. SD - отказ только если
  карта на месте по Detect_SD (`purrgo_sd_card_seen()`, полярность `PURRGO_SD_DETECT_ACTIVE_HIGH`); GNSS (`drv/gnss_link.c`): нет
  байтов 10 с после включения, байты без NMEA/UBX 30 с, замолчал на 30 с, шторм ошибок UART (10 за 10 с), сбой DMA/TX; «нет фикса» не отказ;
  отключение GNSS: EN = Low, VCC снят, запрет включения до пробы.
- **`boot_guard`** (`drv/reset_guard.c`): `TAMP->BKP0R/BKP1R` хранят причину и счётчик перезапусков (IWDG, HardFault, MemManage,
  BusFault, UsageFault, `Error_Handler` -> метка и `NVIC_SystemReset()`); три подряд - останов (излучатель Low, GNSS выкл.,
  аналог панели выкл., HAT спит, Stop 2 без пробуждения; выход - выключатель батарей), 5 мин работы обнуляют счётчик. Вызов
  `early()` стоит до проверки таймбазы.
- **Что не перенесено из старого проекта** (берётся из тега `old-stm32-final`, `stm32/port/...`): `hwtest/*` (`SD_SPEED`, `SD_POWER`,
  `GNSS_BBR`, `STOP_FLOOR`, самотесты E-Ink), `debug_buttons`, `gnss_monitor/diag`, пробуждение по BUSY (`eink_wake`), подсказка
  дисплею о паузе до следующего обновления, host-тесты `sd_power`, `gnss_diag`, очереди `display_eink`.

## Открытые пункты

- Имитацию отказов (`PURRGO_STAGE9_FAULT_INJECT`) из прошивки убрали в 9.1.20; сценарии отказов шага 9.1.19 (SD не отвечает, GNSS молчит,
  дисплей возвращает ошибки, зависание цикла) проверять на коммите `efe28772`. Не записаны замеры тока для сценариев отказов и читалки
  (GNSS Low, строка `GNSS: off`, Stop 2).
- Питание SRAM3 в Stop 2, параметры сна дисплея для навигатора: [`docs/power.md`](../docs/power.md), п. 9.
- Окна GNSS на слабом небе, переход в холодное окно по `COLD_AGE_S`: [`docs/gnss-duty.md`](../docs/gnss-duty.md).
- Сравнение времени кадра карты со старой прошивкой не проводилось (первый кадр 633 мс, кадры из кэша 8-60 мс,
  смена масштаба 0.2-1.3 с).
- `TODO.md` в корне содержит пункты про старый код (`hw_test_stop_floor.c`, `PURRGO_HW_TEST=STOP_FLOOR`, `PURRGO_POWEROFF_PINS`): их
  нужно пересмотреть.
