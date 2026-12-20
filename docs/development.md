# PurrGO — разработка: сборка, тесты, эмуляторы

Для разработчика. Что делает устройство - [`user-guide.md`](user-guide.md), устройство ПО - [`architecture.md`](architecture.md),
железо - [`hardware.md`](hardware.md), результаты замеров - [`measurements/`](measurements/README.md).

## Сборка

Инициализация сабмодулей:

```sh
git submodule update --init --recursive
```

В репозитории две независимые сборки с общим ядром `src/core`:

- **PC** (эмулятор, host-тесты) собирается из **корня репозитория**; конфигурация выбирается
  **CMake-пресетом** из [`CMakePresets.json`](../CMakePresets.json);
- **прошивка STM32U585** собирается из каталога [`purrgostm32/`](../purrgostm32) своими пресетами
  `Debug` и `Release` ([`purrgostm32/CMakePresets.json`](../purrgostm32/CMakePresets.json)), см. раздел «Прошивка».

| Пресет | Что собирается | Окружение |
|---|---|---|
| `win-mingw-debug`, `win-mingw-release` | PC-эмулятор (SDL2) | Windows, MSYS2 ucrt64 (`C:/msys64/ucrt64`) |
| `linux-gcc-debug`, `linux-gcc-release` | PC-эмулятор (SDL2) | Linux, GCC, Ninja, `libsdl2-dev` |
| `linux-gcc-test` | Только ядро + host-тесты, ASan/UBSan (без SDL2) | Linux, GCC, Ninja |
| `macos-debug`, `macos-release` | PC-эмулятор (SDL2) | macOS (Intel и Apple Silicon), Apple clang, Ninja, Homebrew `sdl2` |
| `web-release` | Эмулятор в браузере (WebAssembly) | Emscripten, см. раздел «Web-эмулятор» ниже |

Пресеты, неподходящие для текущей ОС, в списке не показываются.

### Эмулятор на macOS

Нужны Xcode Command Line Tools и Homebrew-пакеты:

```sh
xcode-select --install
brew install cmake ninja sdl2
git submodule update --init --recursive
cmake --preset macos-release
cmake --build --preset macos-release
```

Эмулятор ищет карты, книги и маршруты по относительным путям `../../../../tests/data/...`, поэтому
запускать его нужно из каталога сборки (`tests/data` в git не хранится, см. `.gitignore`):

```sh
mkdir -p tests/data/maps tests/data/books tests/data/routes tests/data/waypts
# карта: содержимое PURRGO/MAPS/<имя>/ из zip действия Build map V4 -> tests/data/maps/<имя>/
cp tests/host/data/sample.pgb tests/data/books/
cd out/build/macos-release/emulator && ./purrgo_emulator
```

Кнопки K1-K4 - клавиши 1-4 (или мышь по кнопкам в окне).

### Visual Studio Code

Откройте корень репозитория, установите расширение CMake Tools и выберите пресет в
строке состояния (для прошивки откройте каталог `purrgostm32/`: расширение STM32Cube for VS Code предоставляет `cube-cmake`).
Каталог `.vscode/` в репозиторий не входит (`.gitignore`), конфигурацию отладки
(Cortex Debug, OpenOCD) настройте локально: она должна брать `.elf` активного пресета.

### Командная строка

PC-эмулятор и host-тесты (из корня репозитория):

```sh
cmake --preset linux-gcc-release
cmake --build --preset linux-gcc-release
```

### Прошивка

Нужны `arm-none-eabi-gcc` в `PATH` и Ninja. Сборка - из каталога `purrgostm32/`:

```sh
cd purrgostm32
cmake --preset Release           # или Debug
cmake --build --preset Release
```

Результат: `purrgostm32/build/<пресет>/purrgostm32.elf` (рядом `.map`); размеры Flash/RAM/SRAM4 линкер печатает в конце
сборки. Общее ядро `src/core`, модули CMake из `cmake/` и `third_party/epd4g` подключаются из корня репозитория.

Уровень логирования (`include/purrgo/logger.h`) выбирается кэш-переменной `PURRGO_LOG_LEVEL`: 0 NONE, 1 ERROR, 2 WARN,
3 INFO, 4 DEBUG. По умолчанию Release собирается с уровнем 1 (только ошибки), Debug - с 4. Пример:
`cmake --preset Release -DPURRGO_LOG_LEVEL=3`. Строка `GNSS FIX: ...` в консоль выводится на любом уровне (`PURRGO_GNSS_FIX_LOG`).

Другие параметры сборки прошивки. Есть два способа передачи:

- **CMake-опция** - `-D<имя>=<значение>` в команде `cmake --preset ...`;
- **флаг компилятора** - макрос C, который CMake-опцией не является. Передавайте его через
  `-DCMAKE_C_FLAGS="-D<имя>=<значение> ..."`, иначе он до компилятора не дойдёт.

| Параметр | Как передать | Назначение |
|---|---|---|
| `PURRGO_WERROR=ON` | CMake-опция | Предупреждения кода проекта - ошибки (включена в CI: host-тесты и сборка прошивки) |
| `PURRGO_LOG_LEVEL=0..4` | CMake-опция | Уровень логирования, см. выше |
| `PURRGO_FRAME_PROFILE=1` | флаг компилятора | После каждого кадра в лог: время счёта, счётчики `fs_hal`, использование стека |
| `PURRGO_LOAD_PROFILE=1` | флаг компилятора | Раз в `PURRGO_LOAD_REPORT_S` (60 с) строки `Load:` (состояние приложения, доли Run, Sleep, Stop 2, пробуждения), `Run:` (Run по источникам: app, gnss, render, disp, sd, log, other) и `Run2:` (pack, spi, presleep, postwake) в лог; см. `loadmon.h` |
| `PURRGO_EINK_VERBOSE=0` | флаг компилятора | Убрать из лога строки `E-Ink: HAT wake/sleep ...` и `[epd4g] init done` (по умолчанию 1); WARN и ошибки дисплея остаются |
| `PURRGO_SWD_OFF_IN_STOP=0\|1` | CMake-опция | Отключать SWD (PA13/PA14) и сбрасывать отладочные биты DBGMCU перед первым Stop 2 (`swd_gate.h`); пусто - по типу сборки: Debug 0 (отладка из IDE), Release 1. Вернуть SWD: NRST |
| `PURRGO_IWDG_TIMEOUT_S=N` | флаг компилятора | Период IWDG в секундах (по умолчанию 32; 0 - IWDG не запускается, для отладки с остановкой) |
| `PURRGO_APP_GNSS=0` | флаг компилятора | Не включать GNSS при старте приложения |

Параметры эмулятора и host-тестов (`PURRGO_BUILD_EMULATOR`, `PURRGO_BUILD_TESTS`, `PURRGO_SANITIZE`, `PURRGO_TRACK_DIAG`,
`USE_MOCK_GNSS`) действуют только в корневой PC-сборке. Результат PC-сборки: `out/build/<пресет>/`, эмулятор -
`out/build/<пресет>/emulator/purrgo_emulator`.

### STM32CubeMX

CubeMX-проект находится в `purrgostm32/` (`purrgostm32.ioc`, `Core/`, `Drivers/`, ...). Перегенерация кода обновляет
`purrgostm32/cmake/stm32cubemx/CMakeLists.txt` и `purrgostm32/cmake/gcc-arm-none-eabi.cmake`; пользовательский
`purrgostm32/CMakeLists.txt` CubeMX не перезаписывает. Линкер-скрипт `STM32U585xx_PURRGO.ld` (секция `.sram4` для LPDMA1)
подменяется там же; при смене стека и кучи в CubeMX его сверяют с `STM32U585xx_FLASH.ld`.

Весь наш код прошивки лежит в `purrgostm32/App/` (`Src/drv`, `Src/port`, `Src/app`); в `purrgostm32/Core/` только файлы
CubeMX (правки - в блоках `USER CODE`). Новый `.c` добавляется в списки `purrgostm32/CMakeLists.txt`. Сторонний FatFs -
`purrgostm32/Middlewares/FatFs`, предупреждений проекта он не получает. После каждой регенерации смотрите `git diff`
сгенерированного кода до замера тока (`docs/power.md`, п. 6).

---

## Версия и загрузочный баннер

При включении (и при запуске эмулятора) на экран выводится баннер: логотип PurrGO, номер версии,
ревизия git и, в Debug-сборке, чёрная плашка `DEBUG BUILD`. Баннер держится
`PURRGO_BOOT_BANNER_MS` = 500 мс (`include/purrgo/boot_banner.h`). На E-Ink эти 0,5 с отсчитываются
**после** окончания полного обновления панели (оно занимает секунды), так что баннер физически виден
дольше; на время обновления главный цикл не запущен, а блокирующее ожидание стоит до
инициализации GNSS и SD. Первый кадр карты после баннера идёт полным обновлением.

- Номер версии - `PURRGO_VERSION` в `cmake/PurrgoVersion.cmake` (можно переопределить:
  `-DPURRGO_VERSION=0.2.0`). Ревизия (`git describe --always --dirty`) и признак Debug подставляются
  в `purrgo_version.h` (каталог `generated` внутри каталога сборки) при каждой сборке, а не только при
  конфигурации. Признак Debug - тип сборки CMake `Debug` (пресеты `*-debug`).
- Логотип - `docs/img/purrgo-logo.svg` (первоисточник) и его растровый рендер `docs/img/purrgo-logo.png`.
  `src/core/ui/boot_logo.c` и `boot_logo.h` **сгенерированы** из PNG скриптом
  `tools/make_boot_logo.py` (нужен Pillow; `--preview out.png` сохраняет превью, `--render-png` сперва
  перерисовывает PNG из SVG, для этого нужен cairosvg). Размер логотипа на экране (высота 152 пикселя,
  ширина по пропорциям) считается скриптом, баннер подстраивается сам. Сгенерированные файлы лежат в
  репозитории, для обычной сборки Python не нужен. При смене картинки перезапустите скрипт и
  закоммитьте результат.

## Тестирование

Host-тесты проверяют переносимое ядро на ПК, без железа и без SDL2. Код запускается под
AddressSanitizer и UndefinedBehaviorSanitizer; платформенный слой подменяется фейковой ФС
с внедрением сбоев (`tests/host/fake_fs.c`).

```sh
cmake --preset linux-gcc-test
cmake --build --preset linux-gcc-test
ctest --preset linux-gcc-test
```

Без CMake (только `gcc`, из корня репозитория): `sh tests/host/run.sh`.

Тесты сгруппированы по подсистемам. Что именно проверяет каждый, написано в комментарии в начале `tests/host/test_*.c`
(так список не расходится с кодом).

| Подсистема | Тесты |
|---|---|
| GNSS | `test_gnss` (кольцевой буфер, разбор NMEA на записанном логе), `test_gnss_receiver` (UBX-кадры, UBX-CFG-VALSET), `test_gnss_ubx` (UBX-расширения M10: PVT, ODO, hAcc, SEC-SIG, MON-RF/VER, [`docs/gnss-ubx.md`](gnss-ubx.md)), `test_gnss_duty` (цикл по EN), `test_gnss_feed`, `test_utc_hint` |
| Карта и графика | `test_map` (парсер Map Format V4, фаззинг), `test_map_mlp_stream`, `test_map_layers`, `test_map_center_persist`, `test_geometry_clip`, `test_gfx_fast_paths`, `test_gfx_line_equiv`, `test_gfx_line_halo` |
| Поиск | `test_poi_search` (простой поиск), `test_map_search` (индекс `search.idx`), `test_smart_search_menu` |
| Экран и интерфейс | `test_marker_pan_battery`, `test_ui_refresh_fixes`, `test_keyboard`, `test_pgo_text`, `test_app_keymap`, `test_app_data_change`, `test_boot_banner`, `test_sound` |
| Трек и время | `test_time_logger`, `test_track_filter`, `test_track_diag`, `test_tracker_mode`, `test_negative_altitude`, `test_logger_retry`, `test_logger_time_gate`, `test_time_unknown`, `test_sd_log_setting`, `test_trig` |
| Навигация | `test_navigation`, `test_waypoint`, `test_wpt_layer`, `test_route`, `test_open_track`, `test_gpx_repair` |
| Питание | `test_power_off_screen`, `test_power_sequence`, `test_power_source`, `test_supply_low`, `test_supply_ui` (индикатор причины остановки записи на карте и в путевом компьютере) |
| Читалка | `test_pgb`, `test_book_reader`, `test_book_search`, `test_book_resume_track` |
| Хранилище и ошибки | `test_sd_spi`, `test_refact_critical`, `test_ram_arena` |

Python-проверки в CI: `tests/check_pgo_text_table.py` (таблица PurrGO-256 в прошивке и компиляторе совпадает) и
`python3 -m unittest tests/test_book_compiler.py` (конвертер книг), `tests/test_poi_categories.py` (таблица категорий простого поиска `src/core/map/poi_categories_gen.h` собрана из `features.csv` и `poi_categories.csv`; после правки любого из них запустить `python3 tools/map-compiler/gen_poi_categories.py`). `tests/audit_maps.py` (аудит бинарных файлов карты, версии V3 и V4 определяются по magic)
запускается вручную и рекурсивно проверяет все карты в каталоге: `python3 tests/audit_maps.py <каталог с картами>`.

Host-тесты драйверов и портов прошивки (`key_logic`, `gnss_link`, `gnss_session`, `fs_hal` с настоящим FatFs на образе FAT16)
лежат в `purrgostm32/tests`; запуск - `purrgostm32/tests/run.sh` (нужны `dosfstools` и `mtools`). Тесты на железе (SD, дисплей,
ток, время кадра) в наборы не входят.

## CI

`.github/workflows/ci.yml` на каждый push и pull request: host-тесты ядра (ASan/UBSan), сборка
PC-эмулятора, сборка прошивки `purrgostm32` (Debug и Release, `-DPURRGO_WERROR=ON`, с выводом использования RAM/FLASH),
host-тесты драйверов прошивки (`purrgostm32/tests/run.sh`), `cppcheck` (блокирующий; ядро, платформа PC и HAL-free
модули `purrgostm32/App/Src/drv`: `sd_spi.c`, `gnss_link.c`, `gnss_session.c`, `key_logic.c`) и `clang-tidy`
(информативный, набор проверок в `.clang-tidy`). Новый файл `purrgostm32/App/Src/drv`, который не включает `main.h` и HAL,
добавляйте в список cppcheck в `ci.yml`.

### Флаги сборки

Код проекта (`src/core`, `src/platform`, `emulator`, пользовательские файлы прошивки)
собирается с `-Wall -Wextra -Wshadow -Wformat=2 -Wconversion -Wdouble-promotion`
(`cmake/PurrgoWarnings.cmake`); сторонний и сгенерированный CubeMX код - без них. Опция
`-DPURRGO_WERROR=ON` превращает предупреждения в ошибки (все флаги набора, включая `-Wconversion`); в CI
она включена для host-тестов и для прошивки (локально по умолчанию выключена). Для
прошивки `-ffunction-sections -fdata-sections -fstack-usage`, `--gc-sections` и
`--print-memory-usage` задаёт CubeMX-тулчейн; для ПК секции добавляются тем же файлом.

---

## Замеры на железе

Отдельной сборки аппаратных тестов (`PURRGO_HW_TEST=...`: `SD_SPEED`, `SD_POWER`, `GNSS_BBR`, `STOP_FLOOR`, самотесты E-Ink)
в прошивке больше нет: прежний проект `stm32/` удалён, его исходники лежат в git под тегом
`old-stm32-final` (`git checkout old-stm32-final`, каталог `stm32/port/hwtest/`). Описание тестов и их результаты сохранились в
[`hardware.md`](hardware.md), [`gnss-retention.md`](gnss-retention.md) и [`measurements/`](measurements/).

Ток по режимам измеряют по протоколу [`power.md`](power.md) (п. 7), записи - `purrgostm32/Curr_measure.txt`; ток самой платы
по режимам МК - отдельный проект `tools/power-bench`.

### Проверка дисплея на железе

Приложение: запуск → карта; открытие меню (вход в 1-bit: одно полное мигание); перемещение курсора по главному меню MENU
(частичное без мигания); возврат на карту; движение маркера (частичное 4 gray); выключение из карты и из меню (экран
выключения в 4 gray). Ток в простое после сна HAT - 0.26-0.27 мА (`purrgostm32/Curr_measure.txt`).

Лимиты `PURRGO_EINK_MONO_PARTIALS_BEFORE_FULL` и `PURRGO_EINK_GRAY_PARTIALS_BEFORE_FULL` по умолчанию равны значениям
библиотеки (`EPD4G_*PARTIALS_BEFORE_FULL` = 10): библиотека сама выполняет полное обновление вместо одиннадцатого
частичного. Питание панели она тоже снимает сама через `EPD4G_AUTO_POWEROFF_MS` = 500 мс простоя. Чем больше лимит, тем
реже мигание всего экрана; поднимать можно не выше проверенного.

Параметры в `purrgostm32/App/Src/drv/eink.c` и `eink.h` (переопределяются `-D`): `PURRGO_EINK_GRAY_PARTIALS_BEFORE_FULL`,
`PURRGO_EINK_MONO_PARTIALS_BEFORE_FULL`, `PURRGO_EINK_GRAY_FULL_MODE` (`EPD4G_FULL_FAST` ~3 с / `EPD4G_FULL_DEEP` ~5 с),
`PURRGO_EINK_MONO_FULL_MODE`, `PURRGO_EINK_SLEEP_AFTER_MS`, `PURRGO_EINK_MAX_FAILURES`.

## Эмулятор на ПК: GNSS и время

Эмулятор (`emulator`) получает GNSS одним из двух способов:

- по умолчанию (`USE_MOCK_GNSS=ON`) - встроенный генератор NMEA;
- с реального приёмника через последовательный порт: сконфигурируйте с `-DUSE_MOCK_GNSS=OFF`
  и запустите `purrgo_emulator COM3` (`COM3` замените на порт приёмника, скорость 9600).

Так GNSS pipeline проверяется на реальном приёмнике до проверки на STM32.

Mock ведёт точку не по прямой, а по ломаной траектории, похожей на путь пешехода: курс держится
на отрезке 15-45 с, затем меняется (изгиб 5-45° или изредка угол 70-110°, поворот растянут на
несколько секунд), скорость гуляет около 5 км/ч, к позиции добавлен шум около 0.7 м. Позиция
считается из курса и скорости, одометр растёт на реально пройденный путь. Генератор
псевдослучайных чисел детерминированный: путь повторяется от запуска к запуску.

Единственный источник времени ядра - `purrgo_system_time_ms()` (на ПК это монотонные
миллисекунды, `src/platform/pc/system_time.c`); эмулятор передаёт в `purrgo_app_tick()`
именно его. Смешивать его с другими часами (например `SDL_GetTicks()`) нельзя: ядро
сравнивает отметки времени, и фикс GNSS ложно сбрасывается по таймауту.

Стартовую точку mock-приёмника можно задать при конфигурации. Например, берег Мёртвого
моря (отрицательная высота):

```sh
cmake --preset linux-gcc-debug -DPURRGO_MOCK_LAT_1E7=315590000 \
      -DPURRGO_MOCK_LON_1E7=354731666 -DPURRGO_MOCK_ALT_M=-430
```

### Питание в эмуляторе

На ПК напряжений нет, поэтому их задают параметры командной строки (перед COM-портом, если он
нужен):

| Параметр | Что делает |
|---|---|
| `--battery-mv=<мВ>` (или `--battery-mv <мВ>`) | напряжение блока батарей, 0..10000 мВ; 0 (по умолчанию) - «не измерено», процент заглушка |
| `--supply-low` | просадка VDD ниже порога записи на SD (как PVD) |
| `--help` | справка |

```sh
./purrgo_emulator --battery-mv=2600              # режим mock GNSS
./purrgo_emulator --battery-mv=2600 --supply-low COM3
```

Остановка записи (`STOP:BAT`, `STOP:B+V`) зависит от источника питания: у NiMH (по умолчанию)
порога нет, поэтому в меню CONFIG выберите ZINC_CARBON (порог 3000 мВ) или LIION_AA (2700 мВ).
Подтверждение по батарее идёт `PURRGO_SUPPLY_BATT_CONFIRM_POLLS` опросов с периодом
`PURRGO_SUPPLY_BATT_POLL_MS` (10 с), так что плашка появится через 20-30 с после выбора источника питания.
`--supply-low` даёт `STOP:VDD` через `PURRGO_SUPPLY_LOW_CONFIRM_MS`. Значения задаются при
запуске; в web-версии `argv` берётся из `Module.arguments` (`emulator/web/shell.html` его сейчас не задаёт). Реализация:
`purrgo/pc_power.h`, `src/platform/pc/power_pc.c`.

---

## Web-эмулятор (WebAssembly + GitHub Pages)

PC-эмулятор (`emulator`) собирается в WebAssembly через Emscripten и запускается в браузере,
в том числе на смартфоне. Ядро (`src/core`) и платформенный слой (`src/platform/pc`) те же, что
в десктопной сборке; отличается только обвязка:

| Что | Десктоп | Браузер |
|-----|---------|---------|
| Окно, рендер | SDL2 (системный) | SDL2 из портов Emscripten, `<canvas>` |
| Основной цикл | `while` + `SDL_Delay` | `emscripten_set_main_loop` (requestAnimationFrame) |
| Кнопки K1-K4 | нарисованы в окне SDL, клавиши 1-4 | HTML-кнопки страницы (`emulator/web/shell.html`), клавиши 1-4, 5 = K1+K4 |
| Файлы | диск, пути `../../../../tests/data/...` | MEMFS: `/maps`, `/books`, `/routes`, `/waypts`, `/tracks`, `/PURRGO.CFG` |
| GNSS | mock или COM-порт | только mock (старт задаётся при сборке) |

Настройки (`PURRGO.CFG`) и треки живут в памяти вкладки и теряются при перезагрузке страницы.

### Публикация на GitHub Pages

1. Один раз: **Settings → Pages → Build and deployment → Source: GitHub Actions**.
2. Workflow `.github/workflows/pages.yml` запускается при push в `main` (если менялись эмулятор,
   ядро, компилятор карт и т. п.) или вручную: **Actions → Web emulator → Run workflow**.
3. Сайт появится по адресу `https://<владелец>.github.io/<репозиторий>/`.

Что делает workflow:

1. Скачивает PBF (Geofabrik), вырезает область `bbox` (`osmium extract`), прогоняет
   `purrgo_osm_optimizer.py` и `purrgo_map_compiler.py`. Результат кэшируется
   (ключ: PBF URL + bbox + код компилятора), поэтому PBF скачивается не при каждой сборке.
2. Кладёт карту в `web-root/maps`, примеры книг (`tests/host/data/sample*.pgb`) в `web-root/books`.
3. Собирает эмулятор пресетом `web-release` с `-DPURRGO_WEB_PRELOAD_DIR=web-root`:
   содержимое `web-root` упаковывается в `index.data` и монтируется в корень виртуальной ФС.
4. Публикует `index.html`, `index.js`, `index.wasm`, `index.data`.

Параметры ручного запуска: `pbf_url`, `bbox` (`lon_min,lat_min,lon_max,lat_max`) и стартовая точка
имитации GNSS (`mock_lat`, `mock_lon`; она должна лежать внутри bbox). Размер образа `index.data`
растёт вместе с областью карты и скачивается браузером целиком при открытии страницы, поэтому
bbox лучше держать в пределах города.

### Локальная сборка

Нужен [emsdk](https://emscripten.org/docs/getting_started/downloads.html) (проверено на 4.0.9)
и переменная окружения `EMSDK`:

```sh
# каталог с содержимым виртуальной ФС: maps/ (файлы карты прямо в maps/), books/ ...
cmake --preset web-release -DPURRGO_WEB_PRELOAD_DIR=/путь/к/web-root \
      -DPURRGO_MOCK_LAT_1E7=539006000 -DPURRGO_MOCK_LON_1E7=275590000
cmake --build out/build/web-release
cd out/build/web-release/emulator && python3 -m http.server 8000
# открыть http://localhost:8000/index.html
```

`file://` не подходит: браузер не даёт загрузить `.wasm` и `.data` с локального диска.
Без `PURRGO_WEB_PRELOAD_DIR` эмулятор запустится, но карты не найдёт.

### Ограничения

- Только имитация GNSS: реальная геопозиция браузера не подключена.
- Своя карта сейчас подключается только пересборкой (через `bbox` в workflow).
- Эмуляция E-Ink упрощённая: частота обновления и серые уровни как в десктопном эмуляторе,
  но без физики ghosting-а.

## Полевой тест фильтров трека

Первый полевой тест (велосипед, ходьба, 8 ч на месте) проведён 13-14.11.2026, итоги и выбранные
пороги: [`docs/measurements/tracks/filter-tuning.md`](measurements/tracks/filter-tuning.md). Ниже процедура для
повторных замеров (длинная велосипедная поездка, EXPEDITION, холодный старт).

Цель: на реальных данных проверить пороги `track_logger.c` — качество фикса (`fix_type` ≥ 2: 2D пишется без `<ele>`;
HDOP ≤ 5, ≥ 4 спутников для 3D и ≥ 3 для 2D), стоянка (< max(0,5 уз, 1,5·sAcc) в пределах зазора), выброс (> 500 м/с) и прореживание
(`FILTER_STANDARD` / `FILTER_EXPEDITION`: шаг, отклонение, хорда, таймаут).

Записанные до сих пор треки (`tools/battery-calibrate/`) уже прошли фильтры, поэтому отброшенные
точки в них не видны. Для теста нужна диагностическая сборка: она пишет **каждую** эпоху GNSS и
помечает, какие фильтры обычная сборка применила бы.

### Что пишется в точку

```xml
<trkpt lat="53.6999993" lon="28.4000336">
  <ele>100</ele>
  <time>2026-11-12T08:30:01Z</time>
  <fix>3d</fix>                  <!-- none / 2d / 3d / dgps: PVT (UBX) или GSA (NMEA) -->
  <sat>9</sat>                   <!-- спутников в решении: PVT numSV или GGA -->
  <hdop>0.90</hdop>              <!-- только NMEA (GSA/GGA): в PVT HDOP нет, остаётся включённым -->
  <extensions>
    <gpxtpx:TrackPointExtension>   <!-- Garmin TrackPointExtension v2 -->
      <gpxtpx:speed>0.08</gpxtpx:speed>    <!-- скорость над землёй, м/с -->
      <gpxtpx:course>84.40</gpxtpx:course> <!-- курс, градусы; только при надёжном курсе -->
    </gpxtpx:TrackPointExtension>
    <pg:hacc>3.52</pg:hacc>      <!-- hAcc, м; только с UBX-NAV-PVT (PURRGO_GNSS_UBX=1) -->
    <pg:bat>100</pg:bat><pg:vbat>4793</pg:vbat>
    <pg:sacc>0.120</pg:sacc>     <!-- sAcc, м/с; только диагностическая сборка и только с PVT -->
    <pg:rej>6</pg:rej>           <!-- только диагностическая сборка, маска ниже -->
  </extensions>
</trkpt>
```

`<fix>`, `<sat>`, `<hdop>`, `gpxtpx:speed` пишутся и в обычной сборке (тег пропускается, если приёмник
значение не прислал). `pg:sacc` и `pg:rej` — только в диагностической; `pg:rej` — сумма битов:

| бит | значение | причина |
|---|---|---|
| 1 | `fix_type` < 3 | нет 3D-фикса |
| 2 | HDOP > 5,0 | только когда hAcc неизвестна (нет PVT): при PVT HDOP не ограничивает, бит не ставится |
| 4 | спутников < 4 | |
| 8 | стоянка | скорость < max(0,5 уз, 1,5·sAcc) (sAcc - только с PVT; порог не выше 4 уз) **и** смещение от последней записанной точки меньше max(15 м, 1,5·hAcc) |
| 16 | выброс | скачок быстрее 500 м/с от опорной точки |
| 32 | прореживание | трек не изменился заметно |
| 64 | hAcc > порога | оценка точности UBX выше `PURRGO_GNSS_TRACK_MAX_HACC_M` (20 м); при известной hAcc бит 2 (HDOP) не ставится |

`pg:rej="0"` — обычная сборка записала бы эту точку. Примеры: `6` = HDOP > 5 и мало спутников;
`32` = точка на прямой, пропущена прореживанием.

При UBX позиция, скорость, `fix_type`, число спутников и hAcc/sAcc берутся из одного кадра PVT и
согласованы между собой. HDOP приходит из NMEA (GGA/GSA) отдельно и может отставать от них на
эпоху; для сверки порогов это несущественно. Если PVT перестал приходить (NMEA-резерв после
`PURRGO_GNSS_PVT_HOLD_EPOCHS` эпох), hAcc/sAcc в точках пропадают, а фильтр качества снова
работает по HDOP.

### Подготовка

1. Собрать прошивку с `PURRGO_TRACK_DIAG`:
   `cmake --preset linux-gcc-release -DPURRGO_TRACK_DIAG=ON` (PC-эмулятор; после смены опции пересоздайте каталог
   сборки или очистите кэш). Для прошивки `purrgostm32` опции нет: в начале `src/core/nav/track_logger.c`
   замените значение по умолчанию на `#define PURRGO_TRACK_DIAG 1` (после теста верните 0).
2. microSD с запасом: диагностическая запись ≈ 0,9 МБ в час. Батарея заряжена; напряжение и заряд
   тоже пишутся в точки, это заодно полезные данные.
3. Время в `<time>` — UTC (из GNSS). Записывайте время начала и конца сценариев в UTC (или с
   поправкой на пояс): по ним вы потом вырежете сценарии из файла.
4. Режим логгера выбирается в меню CONFIG (LOG). Для сценариев A–E ставьте **STANDARD**. Смена режима
   «на лету» продолжает тот же файл, а `pg:rej` считается по режиму, действовавшему в момент точки;
   поэтому сценарий F лучше писать отдельным файлом (например, выключить запись через OFF и снова
   включить нужный режим, либо перезапустить устройство). Режим TRACKER (SCREEN OFF) пишет как
   EXPEDITION.

### Сценарии

Для каждого пишите в блокноте время начала и конца (с точностью до минуты) и что делали.

| | сценарий | длительность | что проверяет |
|---|---|---|---|
| A | **Стоим на открытом месте.** Устройство лежит неподвижно на ровной поверхности под открытым небом (крыша машины, парапет). Не трогать. | 30–60 мин | дрейф позиции и скорости на стоянке: порог 0,5 уз, шаг 5 м, таймаутные точки |
| B | **Стоим при плохом приёме.** Подоконник внутри здания, двор-колодец или под густыми кронами. | 20–30 мин | hAcc ≤ 20 м (при UBX; без PVT — HDOP ≤ 5), ≥ 4 спутников, `fix_type`; скачки позиции при плохом приёме, выбросы |
| C | **Ходьба по маршруту** ~2–3 км в обычном темпе, так как носите устройство: прямые, повороты 90°, один «шпиль» 180°, **прогулка к точке и обратно по той же тропе**, 2–3 остановки по 1–2 мин. | 30–45 мин | прореживание на пешем ходу: шаг, допуск 5 м, поворот/разворот, остановки |
| D | **Ходьба при плохом приёме** (лес, городские улицы между высокими домами) — желательно тот же маршрут C. | 30 мин | шум координат на ходу против допуска 5 м |
| E | **Холодный старт и потеря сигнала.** Включить после нескольких часов выключенного состояния на открытом месте, не ждать фикса — сразу идти; затем зайти в подъезд/подземный переход/тоннель на 1–3 мин и выйти. | 15 мин | первый фикс (ошибочная опорная точка), восстановление приёма, скачки после потери сигнала, порог 500 м/с |
| F | (по желанию) **Повтор C в EXPEDITION** по тому же маршруту, отдельным файлом. | 30–45 мин | допуск 10 м, хорда 1 км, таймаут 15 мин |
| G | **Велосипед** (основной режим применения; модель динамики — Portable): 20–30 мин по ровной дороге и по грунтовке со сменой скорости 3–10 м/с, 90°-повороты, остановка на перекрёстке. Отдельно — медленная езда/ведение велосипеда рядом. | 30 мин | прореживание на 5–10 м/с (на такой скорости точка раз в ~1 с уже заметный шаг; хорда 250 м = 25–50 с), срез углов, порог стоянки при остановках, поведение Portable на медленном ходу |

Если выберете одно — C (или G, если трек почти всегда будет велосипедным) и A дают больше всего.
Сценарии с транспортом уже есть (LIION/ZINK), повторять их не нужно. Если собираетесь сравнить
модель динамики (Portable и Pedestrian, `-DPURRGO_GNSS_DYNMODEL=PURRGO_GNSS_DYN_PEDESTRIAN`),
записывайте C отдельными файлами с каждой моделью: сглаживание приёмника меняет шум координат, на
который настроены допуски прореживания.

### Разбор

С карты забрать `TRACKS/*.gpx` и запустить

```
python3 tools/track-analyze/analyze_diag.py TRACKS/XXXXXXXX.gpx --from 2026-11-12T08:30 --to 2026-11-12T09:00
```

(`--from/--to` — UTC, вырезают один сценарий; можно передать несколько файлов). Отчёт:

1. сколько точек отбросил бы каждый фильтр;
2. распределения `fix`, спутников, HDOP, hAcc, sAcc и доля эпох за порогами;
3. шаг позиции за 1 с по группам HDOP и (3a, только UBX) по группам hAcc;
4. шаг позиции за 1 с по скорости приёмника;
5. самые быстрые скачки между эпохами;
6. итог прореживания: записанных точек, интервал, отклонение ломаной от **всех** эпох.

Как читать:

- **hAcc (UBX) и HDOP / спутники.** Порог (`PURRGO_GNSS_TRACK_MAX_HACC_M`, 20 м) разумен, если в
  сценариях A, C, G доля эпох выше него мала, а в B — заметна и именно за ним шаг позиции (п. 3а)
  выходит за допуск прореживания. Если p95 шага заметно больше уже при hAcc 5–10 м — порог слишком
  мягкий. Для HDOP (только без PVT) логика та же по п. 3. Если в точках без hAcc прореживание пишет
  заметно больше точек на прямой, чем с hAcc — допуск прореживания имеет смысл связать с hAcc. При 3D-фиксе приёмнику нужно ≥ 4 спутников, так что `спутников < 4` почти
  дублирует `fix_type`; если в данных он ничего не добавляет, фильтр можно убрать.
- **Стоянка.** Порог верен, если в сценарии A скорость приёмника держится ниже него, а в C при
  обычном шаге — выше. В п. 4 шаг на «стоячих» скоростях должен быть шумом (сравним с шагом в A), а
  на скоростях выше порога — расти. Сравните скорость на стоянке с sAcc (п. 2): если sAcc сравним с
  порогом (0,26 м/с), скорость ниже порога ничего не гарантирует. Если в A скорость иногда выше 0,5 уз — порог поднять; если на
  медленном ходу (C, остановки и разворот у вьюпойнта) настоящее движение попадает ниже порога —
  опустить.
- **Выброс.** В сценариях A–D бит 16 должен быть нулевым; в E смотрите, какие скачки после потери
  сигнала и первого фикса отбросил фильтр и записалась ли после них опорная точка.
- **Прореживание.** В п. 6 для C/D: отклонение p99 порядка допуска (5 м) — норма; сильно больше — допуск
  или предельная хорда велики; записанных точек слишком много (доля эпох > 15–20 %) — шум GNSS при
  ходьбе заставляет писать точки на прямой, допуск надо поднять. Если разворот «туда и обратно» в C
  потерян (на пике нет точки) — это ошибка, пришлите файл.

Файлы (или вывод скрипта по сценариям) можно прислать, и я предложу правки порогов.

