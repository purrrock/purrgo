# PurrGO — структура репозитория

**PurrGO** — автономный офлайн-GNSS-навигатор и трекер на STM32U585CIU6: векторные карты на microSD, e-Ink дисплей Waveshare 2.7" (4 градации серого), GNSS-модуль G10A-F30 (u-blox M10), запись треков в GPX, читалка книг, сверхнизкое энергопотребление. Расчёта маршрутов нет.

## Как устроен репозиторий (в двух словах)

В репозитории **две независимые прошивки** для одного железа и одна общая платформенно-независимая часть:

| Что | Где | Роль |
|---|---|---|
| Основная прошивка | `purrgostm32/` + `src/core/` + `include/purrgo/` + `third_party/epd4g/` | Полнофункциональное устройство: карта, трекер, поиск, книги, меню, ток простоя на «полу платы» (0.26–0.27 мА). Пошаговая пересборка с нуля (CubeMX) ради снижения тока; собирается из каталога `purrgostm32/` (`cmake --preset Release`). Ведётся по `purrgostm32/Plan.md` |
| Прежняя прошивка (устарела) | `stm32/` | Справочник до шага 9.4 `Plan.md`, затем удаляется. С текущим ядром не собирается (правки ядра в шаге 9.1.13); последнее собираемое состояние - коммит `e77be786`, тег `old-stm32-final` |
| Платформенно-независимое ядро | `src/core/`, `include/purrgo/` | Весь прикладной код: GNSS, карта, навигация, UI, книги, питание. Работает и на STM32, и на PC |
| PC-эмулятор и host-тесты | `emulator/`, `src/platform/pc/`, `tests/host/` | Запуск ядра на компьютере (SDL2 / WebAssembly) и модульные тесты |
| Инструменты PC | `tools/` | Компиляторы карт и книг, просмотрщики, редакторы шрифта и иконок, анализ треков |

Схема зависимостей: `src/core` (портируемое ядро) использует интерфейсы `include/purrgo/*.h` (HAL-абстракции `fs_hal.h`, `display_hal.h`, `gnss_io.h` и т. д.); их реализуют `purrgostm32/App/Src/port/*` (железо) или `src/platform/pc/*` (компьютер).

---

## Корень репозитория

| Файл | Назначение |
|---|---|
| `README.md` | Описание проекта, возможности прошивки, структура репозитория, ссылки на документацию |
| `TODO.md` | Открытые задачи и проверки на железе (выполненные пункты удаляются, история — в `git log`) |
| `PurrGO_STM32U585_PINOUT.md` | Краткая распиновка STM32U585CIU6: что куда запаять |
| `CMakeLists.txt` | Единая точка входа сборки: ядро `purrgo_core`, PC-платформа, эмулятор, host-тесты, а прежняя кросс-сборка (подкаталог `stm32/`, устарела; прошивка собирается из `purrgostm32/`). Опции: `PURRGO_BUILD_EMULATOR`, `PURRGO_BUILD_TESTS`, `PURRGO_SANITIZE`, `PURRGO_TRACK_DIAG`, `USE_MOCK_GNSS` и др. |
| `CMakePresets.json` | Пресеты сборки: `win-mingw-*`, `linux-gcc-*`, `macos-*`; `stm32u5-*` относятся к прежней прошивке. Пресеты прошивки: `purrgostm32/CMakePresets.json` |
| `LICENSE` | Лицензия проекта |
| `.gitignore` | Исключения: выходные каталоги сборки, IDE, артефакты (`*.hex`, `*.bin`, `*.map`), кэши Python, исходные карты (`*.osm`, `*.db`, `*.mlp`, `*.idx`) |
| `.gitattributes` | Для `tests/host/data/*.nmea` отключено преобразование окончаний строк (CRLF сохраняется) |
| `.clang-tidy` | Узкий набор проверок статического анализа для `src/core` и `src/platform/pc` |
| `.clangd` | Указывает clangd на базу компиляции `out/build/stm32u5-release` |

---

## `.github/workflows/` — CI (GitHub Actions)

| Файл | Назначение |
|---|---|
| `ci.yml` | Основной CI (push в `main`/`master`): host-сборка и ctest (`linux-gcc-test`), проверка Python-инструментов, сборка эмулятора, кросс-сборка прошивки `stm32u5-release` с `-Werror`, отчёт о размере и проверка soft-float, статический анализ (cppcheck, clang-tidy) |
| `build-map-v4.yml` | Ручной запуск: скачивает OSM (Беларусь) и собирает карту формата V4 с поисковым индексом (`PURRGO/MAPS/<имя>/`) |
| `pages.yml` | Сборка PC-эмулятора в WebAssembly (Emscripten) с демо-картой и публикация на GitHub Pages |

---

## `cmake/` — вспомогательные модули CMake

| Файл | Назначение |
|---|---|
| `toolchains/stm32u5-gcc-arm-none-eabi.cmake` | Toolchain-файл кросс-сборки под STM32U5 (arm-none-eabi-gcc) |
| `PurrgoWarnings.cmake` | Единые флаги предупреждений проекта |
| `PurrgoMap.cmake` | `purrgo_target_map()`: создаёт linker-map (`<target>.map`) для каждого исполняемого файла |
| `PurrgoVersion.cmake` | Номер версии прошивки (единственное место) и генерация `purrgo_version.h` для загрузочного баннера |
| `PurrgoVersionGen.cmake` | Скрипт режима `-P`: пишет `purrgo_version.h` из шаблона (версия, ревизия git, тип сборки) |
| `version.h.in` | Шаблон `purrgo_version.h` |

---

## `include/purrgo/` — публичные интерфейсы ядра

Заголовки, общие для ядра, STM32-порта и PC-платформы (около 70 файлов). Группы:

| Группа | Файлы |
|---|---|
| Конфигурация железа и питания | `hardware_config.h` (конфигурация целевого железа), `power_config.h` (делитель батареи, ORing), `gnss_hw_config.h`, `gnss_config.h`, `config.h` (настройки устройства, `PURRGO.CFG`) |
| HAL-абстракции (реализуются платформой) | `fs_hal.h` (файловая система), `display_hal.h` (дисплей), `gnss_io.h` (GNSS UART), `system_time.h`, `logger.h`, `sound.h`, `power.h`, `battery.h`, `supply.h` |
| GNSS | `gnss.h`, `gnss_types.h`, `gnss_adapter.h`, `gnss_receiver.h`, `gnss_ubx.h`, `gnss_duty.h` (политика окон включения), `gnss_ring.h` (кольцевой DMA-буфер) |
| Карта и поиск | `map.h`, `map_types.h`, `map_controller.h`, `map_style.h`, `map_search.h`, `poi_search.h`, `purrgo_poi_icons.h`, `track_renderer.h`, `wpt_layer.h` |
| Навигация и треки | `navigation.h`, `route.h`, `waypoint.h`, `geo.h`, `sun.h`, `sun_tables.h`, `trig.h`, `trip_computer.h`, `track_logger.h`, `track_name.h`, `tracker_status.h`, `gpx_parser.h`, `gpx_repair.h` |
| Книги и текст | `book_reader.h`, `book_search.h`, `pgb.h` (формат PGB), `pgo_text.h` (кодировка PurrGO-256) |
| Графика | `gfx_renderer.h`, `gfx_fb2bpp.h`, `gfx_line.h`, `gfx_rect.h`, `gfx_circle.h`, `gfx_polygon.h`, `gfx_text.h`, `gfx_icon.h`, `font5x7.h` |
| UI | `app_fsm.h`, `app_ui.h`, `menu_controller.h`, `keyboard.h`, `search_screen.h`, `boot_banner.h`, `ui/ui_dirty.h` (флаги перерисовки) |
| Система и надёжность | `hw_fault.h`, `hw_health.h` (признание узла неисправным), `boot_guard.h` (защита от циклов перезагрузки), `ram_arena.h`, `render_prof.h` (профилировка кадра), `utc_hint.h`, `purrgo_time.h`, `purrgo_format.h` (замена printf), `types.h` |
| PC-специфика | `pc_display_stats.h`, `pc_gnss_mock.h`, `pc_power.h` |

---

## `src/core/` — платформенно-независимое ядро (`purrgo_core`)

`CMakeLists.txt` собирает всё в библиотеку `purrgo_core`.

### `src/core/gnss/` — приём GNSS
| Файл | Назначение |
|---|---|
| `nmea_parse.c/.h` | Разбор NMEA-предложений |
| `gnss_ubx.c` | Разбор и сборка кадров UBX (u-blox) |
| `gnss_feed.c/.h` | Подача байтов потока из буфера в разборщики (NMEA/UBX) |
| `gnss_receiver.c` | Состояние приёмника, обработка сообщений, конфигурация модуля |
| `gnss_adapter.c` | Приведение разобранных данных к общим типам `gnss_types.h` |
| `gnss.c` | Верхний API GNSS для остального кода |
| `gnss_duty.c` | Автомат окон: когда включать GNSS, сколько ждать фикс, когда выключать (режим экономии/трекера) |

### `src/core/map/` — карта
| Файл | Назначение |
|---|---|
| `map.c`, `map_controller.c` | Основная логика карты, масштаб, центр, автоследование, управление |
| `map_idx.c/.h`, `map_mlp.c/.h`, `map_ram.c` | Чтение файлов карты V4 (`.idx` — пространственный индекс, `.mlp` — геометрия, кэш/память) |
| `map_culling.c/.h`, `map_projection.c/.h` | Отсечение невидимого, проекция координат в экран |
| `map_render.c/.h`, `map_style.c` | Отрисовка кадра карты и стили слоёв |
| `map_search.c`, `poi_search.c` | Умный поиск (по названию и категории) и поиск POI по категориям |
| `poi_categories_gen.h` | Сгенерированная таблица категорий (из `tools/map-compiler/gen_poi_categories.py`, вручную не править) |
| `purrgo_poi_icons.c` | Иконки POI |
| `track_renderer.c`, `wpt_layer.c` | Слои трека и путевых точек поверх карты |
| `map_internal.h` | Внутренние определения модуля |

### `src/core/nav/` — навигация и треки
| Файл | Назначение |
|---|---|
| `navigation.c`, `route.c`, `waypoint.c` | Цель навигации (расстояние, пеленг), слой маршрута из GPX, путевые точки |
| `geo.c`, `sun.c`, `sun_tables.c` | Геодезия; восход/закат (таблицы генерируются `tools/generate_sun_tables.py`) |
| `trip_computer.c` | Путевой компьютер: скорость, курс, высота, время |
| `track_logger.c`, `track_name.c` | Запись GPX на SD с фильтрацией точек (OFF/STANDARD/EXPEDITION), имена файлов треков |
| `logger_retry.c/.h` | Расписание повторных попыток старта/восстановления логгера (5 с, 30 с, 5 мин) |
| `tracker_status.c` | Статус записи трека (в т.ч. низкое питание) |
| `gpx_parser.c`, `gpx_repair.c` | Разбор GPX и восстановление оборванных файлов треков |

### `src/core/book/` — читалка
`book_reader.c`, `book_search.c` — чтение и поиск по книге; `pgb.c` — формат PGB (декодер, сжатие LZ4); `pgo_text.c` — перекодировка Unicode → PurrGO-256.

### `src/core/ui/` — интерфейс
| Файлы | Назначение |
|---|---|
| `app_fsm.c`, `app_ui.c`, `app_keymap.c/.h`, `app_data_change.c/.h` | Конечный автомат приложения, раскладка кнопок, определение «значимого» изменения данных для перерисовки |
| `menu_*.c`, `menu_internal.h` | Меню: главное, слои, POI, путевые точки, конфигурация, обзор каталогов |
| `ui_map.c`, `ui_map_layers.c`, `ui_trip.c`, `ui_book.c`, `ui_menu_main.c`, `ui_wpt_select.c`, `ui_dir_select.c`, `ui_poi_results.c`, `ui_search.c`, `ui_rows.h` | Экраны (карта, трип-компьютер, книга, меню, выбор точки/каталога, результаты поиска) |
| `search_screen.c`, `search_common.c/.h`, `keyboard.c`, `ui_keyboard.c/.h` | Экран умного поиска, общее для двух поисков, экранная клавиатура |
| `ui_dirty.c` | Флаги и отложенная перерисовка (экономия обновлений e-Ink) |
| `boot_banner.c`, `boot_logo.c/.h` | Загрузочный баннер и логотип (`boot_logo.*` генерируется `tools/make_boot_logo.py`) |

### `src/core/gfx/` — графика
Примитивы (`gfx_line.c`, `gfx_rect.c`, `gfx_circle.c`, `gfx_polygon.c`, `gfx_text.c`, `gfx_icon.c`), буфер 2 бита на пиксель `gfx_fb2bpp.c`, рендерер `gfx_renderer.c`, шрифт 5×7 `font5x7.c`.

### `src/core/power/` — питание
`battery.c` (напряжение и заряд батареи), `supply.c` (контроль напряжения питания, предупреждения, остановка записи при низком напряжении), `power.c` (последовательность POWER OFF).

### `src/core/sys/` — системные службы
| Файл | Назначение |
|---|---|
| `config.c` | Настройки устройства и файл `PURRGO.CFG` |
| `purrgo_format.c`, `purrgo_time.c` | Собственный printf-заменитель, работа со временем и датами |
| `utc_clock.c`, `utc_hint.c/priv.h` | «Память о времени» и подсказка приёмнику u-blox (UBX-MGA-INI) для быстрого старта |
| `hw_fault.c`, `hw_fault_service.c`, `hw_health.c` | Учёт сбоев периферии и решение «узел неисправен» (см. `docs/fault-handling.md`) |
| `boot_guard.c` | Защита от цикла перезагрузок |
| `ram_arena.c` | Арена статической памяти |
| `render_prof.c` | Профилировка кадра карты (включается `PURRGO_RENDER_PROF`) |
| `sound.c` | Звуковые сигналы (последовательности тонов) |

---

## `src/platform/pc/` — PC-адаптеры для ядра
Реализации HAL для компьютера: `display_hal.c` (окно/буфер), `fs_hal.c`, `fs_hal_paths.c` (файловая система и пути), `gnss_io.c`, `pc_gnss_mock.c` (имитатор GNSS), `serial_hal.c/.h` (реальный GNSS по COM-порту), `power_pc.c`, `sound_pc.c`, `system_time.c`, `purrgo_logger.c`, `render_prof_pc.c`.

---

## `emulator/` — PC-эмулятор
SDL2-приложение, которое запускает ядро на компьютере; собирается и в WebAssembly.
`src/main.c` (точка входа, главный цикл), `src/display.c`, `src/emu_window.c` и заголовки `include/display.h`, `include/emu_window.h` (окно и эмуляция e-Ink); `web/shell.html` — HTML-оболочка для WebAssembly-сборки; `CMakeLists.txt`.

---

## `stm32/` — основная (старая) прошивка STM32U585

Проект STM32CubeMX + наш код в `port/`.

| Файл/каталог | Назначение |
|---|---|
| `PurrGO_STM32U5.ioc` | Проект STM32CubeMX (настройки выводов и периферии) |
| `CMakeLists.txt`, `CMakePresets.json` | Сборка прошивки; `port/<группа>/*.c` подхватываются автоматически |
| `cmake/gcc-arm-none-eabi.cmake`, `cmake/starm-clang.cmake` | Toolchain-файлы, сгенерированные CubeMX (GCC и ST Arm Clang) |
| `STM32U585xx_FLASH.ld`, `STM32U585xx_RAM.ld`, `STM32U585xx_PURRGO.ld` | Linker-скрипты (первые два — стандартные CubeMX, `_PURRGO` — рабочий вариант проекта) |
| `startup_stm32u585xx.s` | Стартовый код (вектор прерываний) |
| `Core/Inc`, `Core/Src` | Сгенерированный CubeMX код и заголовки |
| `Drivers/` | **Код от ST** (HAL-драйвер STM32U5xx и CMSIS). Генерируется CubeMX |

### `stm32/port/` — наш код прошивки
| Каталог | Содержимое |
|---|---|
| `app/` | `stm32_app.c/.h` — главный цикл и склейка ядра с железом; `node_control.c` — отключение и проба узлов при отказах; `system_time.c`; `purrgo_logger.c` — вывод лога в UART; `render_prof_stm32.c` — счётчик тактов DWT для профилировки |
| `input/` | `buttons.c/.h` — кнопки (K1–K4 на HAT дисплея), `debug_buttons.c/.h` |
| `display/` | `display_eink.c/.h`, `display_stm32.c/.h` — вывод на E-Ink через epd4g и очередь обновлений; `hat_power.c/.h` — сон HAT (~0.3 мА вместо ~1.9 мА); `eink_wake.c/.h` — пробуждение по сигналу BUSY |
| `gnss/` | `gnss_io.c`, `gnss_link.c/.h` (определение скорости UART, смена скорости), `gnss_monitor.c/.h`, `gnss_diag.c/.h`, `gnss_raw.h`, `gnss_stop.h` (GNSS и Stop 2), `gnss_disable.h` (запрет включения неисправного модуля) |
| `storage/` | `sd_card.c/.h`, `sd_spi.c/.h` (протокол microSD по SPI), `sd_power.c/.h` (последовательность питания карты), `fs_hal_stm32.c` (привязка FatFs, кэш секторов и read-ahead), `fattime.c` (время файлов FatFs из GNSS), `fatfs/` — **сторонняя библиотека FatFs (ChaN)** |
| `power/` | `battery_adc.c` (напряжение батареи, ADC1), `power_source.c` (определение внешнего 5 В через LM66200), `power_stm32.c` (POWER OFF), `stop_mode.c/.h` (Stop 2), `supply_pvd.c`, `supply_stm32.h` (контроль VDD через PVD), `timebase.c/.h` (таймбаза HAL на LPTIM1 вместо SysTick), `watchdog.c/.h` (IWDG) |
| `sound/` | `sound_stm32.c/.h` — пьезоизлучатель на TIM16 |
| `hwtest/` | Аппаратные тесты, в навигатор не входят (`-DPURRGO_HW_TEST=...`): `hw_test.c/.h` (SD_SPEED и др.), `hw_test_gnss.c` (GNSS_BBR — что хранит приёмник при выключении), `hw_test_stop_floor.c` (из чего складывается ток POWER OFF), `eink_test.c/.h` (самотест E-Ink) |

---

## `purrgostm32/` — новая прошивка (пошаговый рефакторинг)

Создана ради поиска причины повышенного тока простоя: проект пересобирается с нуля, модули добавляются по одному, после каждого шага замеряется ток.

| Файл/каталог | Назначение |
|---|---|
| `Plan.md` | **План работ и правила**: этапы, выводы, статус |
| `purrgostm32.ioc` | Проект STM32CubeMX |
| `CMakeLists.txt`, `CMakePresets.json`, `cmake/stm32cubemx/CMakeLists.txt` | Сборка (CubeMX-часть + подключение `third_party/epd4g`) |
| `STM32U585xx_FLASH.ld`, `STM32U585xx_RAM.ld`, `STM32U585xx_PURRGO.ld`, `startup_stm32u585xx.s` | Linker-скрипты и стартовый код |
| `Curr_measure.txt` | Замеры тока по этапам |
| `*.log` | Логи UART замеров (`9.1.17.log` и др.) |
| `Core/Inc`, `Core/Src` | Сгенерированный CubeMX код |
| `Drivers/` | **Код от ST** (HAL и CMSIS) |
| `Middlewares/FatFs/` | Сторонний FatFs R0.16 (ChaN) и `ffconf.h` проекта; интерфейс диска `disk_*` реализует `App/Src/drv/sd_drv.c`, `get_fattime()` - `App/Src/port/fattime.c` |
| `App/Inc/drv`, `App/Src/drv` | Драйверы с замеренным током: `log` (лог в USART1 с включением на время вывода), `timebase` (LPTIM1), `batt_adc` (АЦП с опорой VREFINT), `buzzer` (TIM16, тон), `gnss_power` (ключ MT9700-N, линии GNSS_PWR/GNSS_EN), `gnss_session` (когда слать настройку приёмнику), `gnss_link` (контроль связи с модулем: молчание, ошибки UART), `sd_drv` и `sd_spi` (microSD по SPI2 с ключом питания), `hat_power` и `eink` (E-Ink HAT на epd4g: очередь операций, сон HAT, отказ панели), `epd4g_cfg.h`, `buttons` и `key_logic` (EXTI, debounce, SHORT/LONG, комбинация K1+K4), `watchdog` (IWDG), `reset_guard` (причина сброса, счётчик аварийных перезапусков, останов), `clock` (MSIS 4 МГц ↔ PLL 80 МГц), `stackmon` (контроль стека) |
| `App/Inc/app`, `App/Src/app` | `app_main` - главный цикл приложения: тик ядра, кнопки -> конечный автомат, перерисовка, вклад в расчёт сна. Сам сон (Stop 2 / Sleep, будильник) - в `Core/Src/main.c` |
| `App/Inc/port`, `App/Src/port` | Реализации интерфейсов ядра (`include/purrgo/*.h`): `system_time`, `logger` (вывод в UART и копия в `LOGS/LOG.TXT`), `fs_hal` (чтение и запись на SD через FatFs, read-ahead, CLMT, мягкая парковка карты по простою), `fs_cache` (кэш секторов), `fattime`, `display_hal` (E-Ink), `gnss_io` (LPUART1 + LPDMA1, кольцо в SRAM4), `power` (батарея, PVD, внешнее 5 В, POWER OFF), `sound` (проигрыватель сигналов), `node_control` (отключение и проба узлов при отказах) |
| `tests/` | Host-тесты драйверов и портов (ASan + UBSan, запуск `tests/run.sh`, в CI): `key_logic_test.c`, `gnss_link_test.c`, `gnss_session_test.c`, `fs_hal_test.c` (порт файловой системы на образе FAT16 с настоящим FatFs) |

---

## `third_party/` — сторонний код
### `third_party/epd4g/`
Библиотека частичного обновления E-Ink в 4 градациях серого для Waveshare 2.7" V2 (часть проекта).
- `include/` — `epd4g.h`, `epd4g_bw.h` (1-bit режим), `epd4g_fb.h`, `epd4g_config.h`, `epd4g_port.h` (интерфейс порта)
- `src/` — `epd4g.c`, `epd4g_fb.c`
- `port/stm32_hal/epd4g_port_stm32_hal.c` — реализация порта на STM32 HAL
- `tests/` — host-тесты (`Makefile`, `test_epd4g.c`, `golden.inc`; `tools/gen_golden.c` и `tools/stub/` — генератор эталонов и заглушки Waveshare)
- `README.md`, `NOTICE.md` (происхождение кода), `LICENSE`, `CMakeLists.txt`

---

## `tests/` — тесты
| Файл/каталог | Назначение |
|---|---|
| `host/` | **Host-тесты ядра на C** ( `test_*.c`, каждый — отдельный бинарник; ASan/UBSan). `CMakeLists.txt` и `run.sh` — запуск через ctest или скриптом |
| `host/test_*.c` | Покрывают: GNSS (`test_gnss*`, `test_gnss_ubx`, `test_gnss_duty`, `test_gnss_link`), карту и поиск (`test_map*`, `test_map_search`, `test_poi_search`), навигацию и треки (`test_navigation`, `test_route`, `test_waypoint`, `test_track_filter`, `test_logger_*`, `test_gpx_repair`, `test_tracker_*`), книги (`test_pgb`, `test_book_*`, `test_pgo_text`), графику (`test_gfx_*`, `test_geometry_clip`), UI (`test_ui_*`, `test_keyboard`, `test_app_*`, `test_smart_search_menu`), питание и SD (`test_power_*`, `test_supply_*`, `test_sd_*`), время и систему (`test_time_*`, `test_utc_hint`, `test_boot_guard`, `test_hw_health`, `test_ram_arena`, `test_degraded_mode` и др.) |
| `host/fake_*.c/.h`, `fake_hat_power.c`, `ff_stub/`, `stm32_shim/` | Заглушки для тестов: фейковая файловая система и питание, заглушка FatFs, заглушки CubeMX-заголовков (`main.h`, `spi.h`) |
| `host/fs_cache_stm32_check.c` | Проверка кэша секторов `fs_hal_stm32.c` на заглушке FatFs |
| `host/gfx_line_ref.c`, `gfx_line_orig.inc` | Эталонная (прежняя) реализация линий для проверки эквивалентности после ускорения |
| `host/eink_selftest_host.c` | Host-вариант самотеста E-Ink |
| `host/data/` | Тестовые данные: `gnss_sample.nmea`, эталонные книги `*.pgb` и их генератор `make_sample_pgb.py`, `search_fold_vectors.txt`, `make_search_map.py` и `search-map/` (маленькая карта V4 для теста поиска) |
| `audit_maps.py` | Аудит бинарных файлов карт на соответствие формату V4 |
| `check_pgo_text_table.py` | Сверка таблицы `pgo_text.c` с картой символов компилятора |
| `test_book_compiler.py`, `test_map_compiler_v4.py`, `test_map_viewer_v4.py`, `test_map_viewer_gui.py`, `test_sim_map_io.py`, `test_name_stopwords.py`, `test_poi_categories.py`, `test_search_fixture.py` | Python-тесты инструментов из `tools/` |

---

## `tools/` — инструменты (PC)
| Файл/каталог | Назначение |
|---|---|
| `map-compiler/` | **Компилятор карт OSM → формат PurrGO V4**: `purrgo_map_compiler.py` (главный), `purrgo_osmparser.py`, `purrgo_osm_optimizer.py`, `purrgo_geometry.py`, `purrgo_simplify.py` (упрощение LOD), `purrgo_models.py`, `purrgo_lookup.py`, `purrgo_bin_writer.py` / `purrgo_bin_writer_v4.py`, `purrgo_idx_v4.py`, `purrgo_search.py` (поисковый индекс), `sim_map_io.py` (оценка нагрузки на SD при отрисовке), `gen_poi_categories.py`; таблицы `features.csv`, `search_categories.csv`, `poi_categories.csv`; скрипты `compile-v4.sh` / `.cmd`; `README.md`, `requirements.txt` |
| `book-compiler/` | Конвертер книг (txt, fb2, epub) в PGB: `purrgo_book_compiler.py`, `PGB-format.md` (спецификация), `README.md`, `requirements.txt` |
| `map-viewer.py`, `map-viewer-gui.py` | Просмотрщик/валидатор карт V3/V4 и графическая оболочка к нему |
| `track-analyze/analyze_diag.py` | Анализ GPX диагностической сборки (подбор порогов фильтра трека) |
| `battery-calibrate/vbat.py` | Строит кривую разряда (напряжение на элемент по времени) из GPX-трека с полем `pg:vbat` |
| `power-bench/` | **Отдельная прошивка** замера тока платы в разных режимах (Run/Sleep/Stop/Standby). Своя сборка и свой CubeMX: `power-bench.ioc`, `PurrGO_PowerBench/` (CMake, linker-скрипты, startup), `Core/`, `App/` (`bench_main.c`, `bench_clock.c`, `bench_work.c`, `bench.h`), `Drivers/` (**код от ST**), `Measurements/` (CSV с мультиметра и логи), `README.md`, `RESULTS.md` (итоговая таблица) |
| `generate_sun_tables.py` | Генератор `sun_tables.*` |
| `make_boot_logo.py` | Генератор `boot_logo.c/.h` |
| `purrgo_font_editor.py`, `font_viewer.py` | Редактор и просмотрщик шрифта 5×7 |
| `purrgo_icon_editor.py`, `purrgo_icon_viewer.py` | Редактор и просмотрщик иконок |
| `osm_geometry_stats.py` | Статистика геометрии OSM-файла |
| `check_softfloat.sh` | Проверка `.elf` на программные float-вызовы (ядро целочисленное) |
| `ai_project_dump.py` | Выгрузка проекта в один текстовый файл (для передачи ИИ-ассистенту; результат в `.gitignore`) |

---

## `docs/` — документация
| Файл/каталог | Назначение |
|---|---|
| `user-guide.md` | Руководство пользователя |
| `hardware.md` | Железо: платформа, GNSS, дисплей, microSD, питание, правила ведения распиновки |
| `architecture.md` | Архитектура ПО (на английском) |
| `development.md` | Сборка, тесты, CI, аппаратные тесты, эмуляторы, полевой тест |
| `HowTo_build_test.md` | Короткая шпаргалка с командами сборки (`-DPURRGO_HW_TEST=...` и т. д.) |
| `eink.md` | Драйвер E-Ink (epd4g) |
| `fault-handling.md` | Сценарии отказов SD, GNSS, дисплея, МК и реакция прошивки |
| `font-encoding.md` | Кодировка PurrGO-256 для шрифта 5×7 |
| `gnss-ubx.md` | UBX-расширения для u-blox M10 |
| `gnss-retention.md` | Что G10A-F30 сохраняет при выключении и сбросах (результаты теста GNSS_BBR) |
| `map-format-v4.md`, `map-conformance.md` | Нормативная спецификация формата карты V4 и требования соответствия |
| `design/poi-search.md` | Проектный документ: поиск объектов на карте |
| `wiring/` | Схема подключения: `gen_wiring.py` (генератор), `purrgo_wiring.svg/.png` |
| `img/` | Логотипы и фотографии устройства |
| `datasheets/` | Даташиты и схемы: `STM32U585CIU6/` (даташит, схема и распиновка WeAct), `GNSS_modules/U-blox M10/` (G10A-F30, MAX-M10S, MIA-M10Q, описание интерфейса UBX), `Display_modules/E-Ink/` (Waveshare 2.7" V2), `Power/` (LM66200, TPS63802, MT9700-N, батарейный отсек), `SD-card_reader.webp` |
| `measurements/` | Результаты замеров и логи (ниже) |

### `docs/measurements/`
| Файл/каталог | Содержимое |
|---|---|
| `README.md` | Индекс замеров, итоги самотестов E-Ink, профилировка кадра |
| `Current/Release, <дата>/` | Замеры потребляемого тока по сценариям (CSV `timestamp;value mA`, `*_meas.txt`) |
| `Batt-discharge/` | Кривые разряда: `LIION.txt`, `ZINK-CARBON.txt` |
| `tracks/` | Записанные треки, `filter-tuning.md` (подбор фильтра трека) |
| `Logs/` | Логи |
| `SD-speed-test-result.txt` | Скорость чтения microSD |
| `purrgo-stack-ram-monitor.txt` | Монитор стека и RAM |
| `map-frame-profile.md` | Профиль времени кадра карты |
| `PSMOO diag.txt` | Диагностика режима PSMOO |

---

## Каталоги кода от производителя (STM32)

Эти каталоги генерирует STM32CubeMX; вручную их править не нужно.

| Путь | Что это |
|---|---|
| `stm32/Drivers/`, `purrgostm32/Drivers/`, `tools/power-bench/Drivers/` | Копии пакета STM32Cube: **`STM32U5xx_HAL_Driver/`** (`Inc/`, `Src/`, `Inc/Legacy/`) — HAL-драйверы периферии STM32U5, **`CMSIS/Include/`** — заголовки ядра Cortex-M33 от Arm, **`CMSIS/Device/ST/STM32U5xx/Include/`** — регистровые определения STM32U5 |
| `*/Core/` в `stm32/`, `purrgostm32/`, `tools/power-bench/` | Сгенерированная инициализация периферии (с блоками `USER CODE`) — меняется через `.ioc`, а не руками |
| `*/startup_stm32u585xx.s`, `*/system_stm32u5xx.c` | Стартовый код и начальная настройка системы от ST |
| `stm32/port/storage/fatfs/` | Сторонний FatFs (ChaN), не от ST |
