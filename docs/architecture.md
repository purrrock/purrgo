# PurrGO Software Architecture

## 1. Purpose

PurrGO is an autonomous offline GNSS navigator and track logger for resource-constrained embedded hardware.

The device provides:

* GNSS positioning;
* track recording;
* offline vector-map display;
* waypoint navigation;
* physical-button control;
* low-power operation.

PurrGO does **not** perform turn-by-turn route calculation. It is a navigator/logger, not a routing engine.

The software is developed and validated on a PC before deployment to STM32.

---

# 2. Architectural Principles

The software is divided into three main layers:

```text
+-----------------------------+
|         Application         |
|   PC / STM32 / Emulator     |
+--------------+--------------+
               |
               v
+-----------------------------+
|       Platform adapters     |
| PC / STM32                  |
+--------------+--------------+
               |
               v
+-----------------------------+
|        Portable core        |
| GNSS / navigation / map /   |
| track / graphics / geo      |
+-----------------------------+
```

The main rules are:

1. Application logic belongs in the portable core whenever possible.
2. Hardware and operating-system dependencies belong in platform adapters.
3. Application entry points compose the core with a platform.
4. The same core code is used on PC and STM32.
5. The core must not depend on STM32 HAL, CMSIS, Win32 or a concrete filesystem, UART, SPI or display driver.
6. External resources are accessed through interfaces supplied by the application/platform layer.
7. Memory usage should be bounded and predictable.
8. Map data is precompiled on the PC; the STM32 does not perform general-purpose GIS processing.
9. Production map/navigation code does not require floating-point arithmetic.
10. GNSS, storage, display and navigation processing have independent update rates.

---

# 3. Repository Structure

The main architectural boundaries are:

```text
purrgo/
├── emulator/               # PC emulator (SDL2, WebAssembly)
├── stm32/                  # STM32U585 firmware: CubeMX project (microSD over SPI2)
│   └── port/               # all project code of the firmware (CMake globs port/<group>/*.c)
│       ├── app/            #   main-loop wrapper, system time, logger
│       ├── input/          #   buttons
│       ├── display/        #   display, E-Ink update queue
│       ├── gnss/           #   UART+DMA input, link setup, diagnostics
│       ├── storage/        #   SD over SPI, FatFs (storage/fatfs), filesystem glue
│       ├── hwtest/         #   hardware tests and E-Ink self-test (not part of the navigator)
│       └── power/          #   supply, battery, PVD, HAL timebase (LPTIM1), Stop 2
│
├── include/
│   └── purrgo/             # Public interfaces
│
├── src/
│   ├── core/               # Portable application logic, grouped by subsystem:
│   │   ├── gnss/           #   GNSS input (NMEA, UBX), receiver control
│   │   ├── map/            #   map index, rendering, projection, waypoint and track layers
│   │   ├── nav/            #   navigation, routes, waypoints, geodesy, sun, track logger
│   │   ├── book/           #   book reader (PGB), search, text transcoding
│   │   ├── power/          #   supply, battery, shutdown sequence
│   │   ├── ui/             #   state machine, screens, menus, keyboard
│   │   ├── gfx/            #   drawing primitives and font
│   │   └── sys/            #   configuration, time, printf replacement (purrgo_format)
│   └── platform/
│       └── pc/             # PC adapters
│
├── tests/
│   ├── host/               # Host unit tests (fake filesystem, sanitizers)
│   └── audit_maps.py       # Binary map auditor
│
├── tools/                  # Build-time and development tools
├── third_party/            # External dependencies (submodules)
├── cmake/                  # Toolchain files, warning flags
└── docs/                   # Project documentation
```

`include/purrgo/` contains public interfaces. Their implementations are located in `src/`.

---

# 4. Portable Core

`src/core/` contains hardware-independent application logic, split into subsystem folders
(`gnss`, `map`, `nav`, `book`, `power`, `ui`, `gfx`, `sys`). Private headers are included by a
short name inside one subsystem and with the subsystem prefix across subsystems
(`#include "map/map_projection.h"`); public interfaces stay flat in `include/purrgo/`.

Its responsibilities include:

* GNSS data processing;
* navigation state;
* geographic calculations;
* coordinate transformations;
* track processing;
* waypoint calculations;
* map access and rendering logic;
* graphics primitives;
* supporting mathematics.

The core is the primary target for deterministic PC testing.

## Core restrictions

Core code must not directly access:

* STM32 HAL or CMSIS;
* Win32 or other OS-specific APIs;
* GPIO;
* UART;
* SPI;
* DMA;
* timers;
* display controllers;
* SD-card drivers;
* concrete filesystem implementations.

The core should use fixed-width integer types where representation matters and make units, scaling and byte order explicit.

Dynamic allocation should be avoided or strictly controlled.

---

# 5. Platform Layer

`src/platform/` adapts external hardware and operating-system services to interfaces used by the core.

## PC

`src/platform/pc/` provides services required by the emulator and host tests, such as:

* serial I/O;
* filesystem access;
* GNSS input (serial port or mock generator);
* display and logger adapters.

The PC environment is a development and validation platform, not a separate navigation implementation.

## STM32

The STM32 platform adapters implement the interfaces declared in
`include/purrgo/`. All project code of the firmware lives in `stm32/port/`,
grouped by function (`app`, `input`, `display`, `gnss`, `storage`, `power`);
`stm32/Core/` holds only STM32CubeMX-generated code:

* UART + DMA GNSS input (`gnss_io.c`: LPUART1_RX with an LPDMA1 linked-list circular
  channel; the ring-buffer logic is in the portable header
  `include/purrgo/gnss_ring.h` and is covered by host tests);
* microSD + FatFs (`fs_hal_stm32.c`, `sd_card.c`, `storage/`):
  the card is on SPI2 (the 48-pin package has no SDMMC) with the HAL-free card
  protocol in `storage/sd_spi.c` (host-tested) and FatFs R0.16 in `storage/fatfs`
  (see `docs/hardware.md`, section microSD). `fs_hal_stm32.c` keeps a built-in 64-sector LRU cache
  (in map mode a 768-sector cache is attached from the shared RAM arena, `ram_arena.h`),
  builds a FatFs cluster link map (CLMT, fast seek) for read-only files of 256 KB and
  more (map files), and supports an optional per-file read-ahead
  (`purrgo_fs_set_read_ahead`, a single multi-sector SD request per cache miss; the map
  uses a fixed 4-sector block for `.mlp` and an adaptive block of up to 8 sectors for `.idx`,
  `purrgo_fs_set_adaptive_read_ahead`);
* display drivers (`display_eink.c`, `display_stm32.c`);
* buttons (`buttons.c`, `debug_buttons.c`);
* system time and logger (`system_time.c`, `purrgo_logger.c`);
* power control (`power_stm32.c`);
* GNSS link and diagnostics (HAL-free, host-tested, in `gnss/`): `gnss_link` (UART speed search and
  switch 38400 -> 115200 with fallback), `gnss_diag` (link state),
  `gnss_monitor.c` (periodic log report);
* battery and supply monitoring: `battery_adc.c` (ADC1, VREFINT) and `supply_pvd.c` (PVD) in `power/`,
  the policy is in the portable `src/core/power/battery.c` and `supply.c`.

Board-specific peripheral configuration and pin assignments belong outside the portable core.
Code generated by STM32CubeMX (`main.c`, `gpio.c`, `spi.c`, ...) and vendor libraries
(`Drivers/`, `Middlewares/`) are not edited by hand.

## GNSS receiver specifics

Receiver-specific commands (u-blox M10 UBX-CFG-VALSET for the release G10A F30) live in the
portable `src/core/gnss/gnss_receiver.c` (`purrgo/gnss_receiver.h`): it only builds the frames, and the
platform passes a byte-send callback (`gnss_io.c` on STM32). The receiver model is selected by
`PURRGO_HW_GNSS_RECEIVER` in `gnss_hw_config.h` (included from `hardware_config.h`). Generic GNSS processing remains in the portable
core (`src/core/gnss/gnss.c`, `gnss_adapter.c`).

---

# 6. Application Layer

## Emulator

`emulator/` is the PC application: it runs the portable core with an SDL2 window instead of
the e-ink display and takes GNSS data from a mock generator or from a real receiver on a serial
port. A typical data flow is:

```text
GNSS (mock / serial port)
  |
  v
PC transport
  |
  v
GNSS parser
  |
  v
portable core
  |
  +--> navigation
  +--> track
  +--> map
  +--> UI/output
```

## STM32

`stm32/` is the composition point for the final firmware.

It connects:

```text
STM32 platform
      |
      +--> GNSS
      +--> storage
      +--> display
      +--> buttons
      +--> power
      |
      v
portable application core
```

Navigation algorithms should not be duplicated in the STM32 application.

---

# 7. GNSS and Navigation

GNSS processing is separated into three stages:

```text
GNSS receiver
      |
      v
transport
      |
      v
NMEA / UBX parsing
      |
      v
normalized GNSS data
      |
      v
navigation state
```

Receiver-specific communication belongs to the platform layer.

The navigation subsystem consumes normalized GNSS data and provides state used by:

```text
             navigation state
              /      |       \
             v       v        v
          track    waypoint   map
                    navigation
```

Waypoint navigation provides position-to-waypoint information such as distance and bearing.

PurrGO does not calculate routes.

---

# 8. Track Recording

Track recording consumes normalized navigation data:

```text
GNSS
 |
 v
navigation state
 |
 v
track processing
 |
 v
buffer
 |
 v
GPX
 |
 v
storage
```

Storage access is performed through a platform abstraction.

`src/core/nav/track_logger.c` writes a point only when the track visibly changes: deviation from the continuation
of the last recorded segment (turn), a reversal, a maximum chord length, or a timeout. The tolerances depend
on the mode (`LOGGER_MODE_STANDARD`, `LOGGER_MODE_EXPEDITION`; `LOGGER_MODE_OFF` disables recording), the
arithmetic is integer only. Quality filters (fix type, HDOP, satellite count, standing, outliers) are applied
before that; the values are in `track_logger.c` and `docs/development.md` (field test of the track filters). The track shown on the screen is
kept in a RAM ring (`TRACK_RAM_MAX_POINTS`) independently of the file. Points carry `<fix>`, `<sat>`, `<hdop>`
and battery and speed extensions. The menu item `TRACKER (SCREEN OFF)` records in the expedition mode with the
display switched off; the way out is the K1+K4 combination (`docs/user-guide.md`).

When the supply voltage is low, `supply.c` closes the track file (GPX footer) and stops writing to the card;
reading from the card continues. The reason (VDD dip, battery ADC, or both) is exposed to the UI by
`purrgo_supply_reason()` / `purrgo_supply_reason_text()` and shown as a persistent indicator on the map
(`STOP:VDD` / `STOP:BAT` / `STOP:B+V` in place of the REC state) and on the trip computer (an inverted
`REC STOP: LOW ...` bar in the top line).

Buffering and batched writes are used to reduce unnecessary storage activity and support low-power operation.

---

# 9. Map Subsystem

PurrGO uses **precompiled vector maps**.

The map workflow is:

```text
OSM/source data
      |
      v
PC map compiler
      |
      v
PurrGO map package
      |
      v
microSD
      |
      v
STM32 map subsystem
      |
      v
graphics
      |
      v
display
```

The STM32 does not compile OSM data or perform general-purpose GIS processing.

The map subsystem performs:

1. spatial selection;
2. binary map access;
3. visibility/culling;
4. coordinate projection;
5. rendering.

The binary map format is defined exclusively in:

```text
docs/map-format-v4.md
```

Map compiler usage is documented in:

```text
tools/map-compiler/README.md
```

Binary-format conformance requirements are documented in:

```text
docs/map-conformance.md
```

## Layer drawing order

Порядок отображения слоёв на дисплее, от самого нижнего к верхнему. Слои 1-4 и 6 (файлы карты) описаны таблицей
`k_layers` в `src/core/map/map.c`: имена файлов, переключатели конфига, цвета и порядок отрисовки заданы там одной
строкой на слой, открытие и закрытие файлов идёт одним циклом по таблице. Новый слой карты - новая строка в таблице
(и поля переключателей в `purrgo_map_render_params_t`) плюс строка в этом списке.

1. landuse — полигоны; пляж, песок, дюны, галька и осыпь — тёмно-серые точки 4×3 px в шахматном порядке без контура
2. water — полигоны (`water.idx/.mlp`): чёрная заливка, контур 1 px тёмно-серый; болото — горизонтальные чёрные штрихи 4 px в шахматном порядке без контура; ледник — тёмно-серые снежинки 5×5 px без контура
3. waterways — линии рек, ручьёв и каналов (`waterways.idx/.mlp`): чёрная линия: крупные водотоки (река, канал) 3 px, малые (ручей) 1 px. Включается тем же переключателем Water, что и water; подписей нет
4. roads — линии
5. подписи полигонов landuse и water: ставятся в очередь при отрисовке слоёв и выводятся одним проходом после roads (поверх дорог, с проверкой коллизий)
6. POI — точки
7. подписи POI
8. route — линии: GPX-файл из каталога ROUTES или записанный трек из TRACKS (`app_config.route_from_tracks`), чёрная линия 3 px с белой линией 1 px по центру (`route.c`)
   Недописанный трек (обрыв без `</trkseg></trk></gpx>`) при открытии чинится на SD: тем же проходом чтения `gpx_repair.c` находит конец последней целой точки, `route.c` обрезает хвост (`purrgo_fs_truncate`) и дописывает закрывающие теги. Файл, который ведёт логгер, не трогается; файлы ROUTES - только при `-DPURRGO_GPX_REPAIR_ROUTES=1`.
9. waypoints — иконка белая булавка для каждой точки `<wpt>` выбранного маршрута и всех GPX-файлов каталога WAYPTS, не более 64 точек (`wpt_layer.c`)
10. track — линии: чёрная линия 2 px с белой обводкой 1 px с каждой стороны, всего 4 px (`track_renderer.c`, обводка - `gfx_draw_thick_line_halo`), чтобы отличаться от ручья (чёрная линия 1 px без обводки)
11. цель навигации (WAYPOINT) — иконка черная булавка, остриё в точке цели
12. перекрестие центра карты — иконка; только при выключенном автоследовании (карта сдвинута кнопками), это точка для WAYPOINT > MAP CENTER
13. хвост трека — отрезок от последней записанной точки трека до маркёра GNSS, тем же стилем, что и track (`purrgo_track_render_tail()`). Точки пишутся по фильтру (отклонение, шаг, таймаут), поэтому конец записанного трека отстаёт от маркёра; хвост соединяет их. Рисуется только при фиксе, включённом слое трека и идущей записи. Временный: не хранится, а стирается возвратом фона и рисуется заново при каждом движении маркёра
14. GNSS marker. Фон под хвостом и маркёром (рамка маркёра ∪ рамка хвоста, до всего окна карты) сохраняется в кэше `marker_bg_cache` (2 бита на пиксель, около 10,8 КБ); при обновлении сначала возвращается фон, потом дорисовываются новые отрезки трека, потом сохраняется фон, рисуются хвост и маркёр (`ui_map.c`)

---

# 10. Graphics and Display

The map renderer is independent of the physical display controller.

```text
map renderer
     |
     v
graphics primitives
     |
     v
framebuffer / graphics context
     |
     v
display adapter
     |
     v
physical display
```

This allows the same rendering logic to be used by the PC environment and STM32 firmware.

Display updates are independent of GNSS updates. A new GNSS fix does not necessarily require a complete display refresh.

The release display is:

```text
Waveshare 2.7inch e-Paper HAT
176 × 264 pixels
4 grayscale levels
SPI
portrait orientation
```

Hardware details are documented in `docs/hardware.md`.

The driver of the e-ink panel (library `epd4g`, the queue layer `display_eink.c`, refresh modes and limits) is described in [`eink.md`](eink.md).

---

# 11. Storage

Persistent storage is provided by microSD on the target device.

The logical application data lives under `0:/PURRGO/` on the card:

```text
MAPS/<name>/   precompiled maps
TRACKS/        recorded tracks (GPX)
ROUTES/        routes (GPX)
WAYPTS/        waypoints (GPX)
BOOKS/         e-books (.PGB)
LOGS/          diagnostic log (SD LOG)
PURRGO.CFG     configuration
```

Application logic accesses storage through an abstraction rather than directly through the SD-card or filesystem implementation.

This allows the same core logic to operate with a PC filesystem during development.

---

# 12. Power Management

Low power consumption is an architectural requirement.

The application must be able to manage major power consumers independently where supported by the hardware:

```text
                 +--> GNSS
                 |
                 +--> display activity
                 |
power policy ----+--> storage activity
                 |
                 +--> MCU operating mode
                 |
                 +--> peripherals
```

The system should spend as much time as practical in low-power states between meaningful events.

Display refreshes, storage operations and GNSS activity should therefore be controlled independently rather than tied to a single continuous processing loop.

Hardware-specific power control belongs to the STM32 platform adapters.

Current state (details and open work: `TODO.md`, P1): between events the MCU waits in Stop 2 in every mode
(`purrgo_stm32_idle()`, woken by buttons, GNSS data, E-Ink BUSY or an LPTIM1 alarm; plain Sleep (`WFI`) is used
when Stop 2 is not allowed at that moment). The GNSS receiver is switched off through its EN pin on POWER OFF and
in the book reader mode (`purrgo_gnss_power_off()`); in navigation it runs in u-blox PSMCT, and in the screen-off
tracker the firmware cycles it through EN (`docs/gnss-ubx.md`). The e-ink panel is put to sleep after one second
of inactivity. The SD card is parked (power switch off) after 30 s without open files and wakes on the next
file access (`docs/hardware.md`, «Питание карты»). Shutdown (`src/core/power/power.c`) stops the logger, saves the
configuration, unmounts the card, shows the final screen and enters Stop 2 woken by K1 (wake-up resets the MCU);
Standby is not used.

---

# 13. Data and Dependency Flow

The preferred dependency direction is:

```text
        applications
             |
             v
        platform
             |
             v
           core
```

The core may receive abstract interfaces for external resources:

```text
application
     |
     +---- creates/configures adapter
     |
     v
  interface
     |
     v
    core
```

The reverse dependency is prohibited:

```text
core
 |
 +--> STM32 HAL       forbidden
 +--> Win32           forbidden
 +--> concrete SD     forbidden
 +--> display driver  forbidden
 +--> concrete UART   forbidden
```

This separation is what allows the portable core to move from PC to STM32 without rewriting the application algorithms.

---

# 14. Resource Management

PurrGO targets resource-constrained STM32 hardware.

Preferred techniques are:

* fixed-width integer types;
* caller-owned buffers;
* bounded arrays;
* static buffers where practical;
* streaming parsing;
* spatial culling before geometry processing;
* batched storage operations;
* avoidance of unnecessary data copies;
* controlled dynamic allocation.

The production map/navigation path uses integer/fixed-point representations and does not depend on floating-point arithmetic.

PC-side tools are not subject to this runtime restriction.

---

# 15. Error Handling

External data must be treated as potentially malformed.

This includes:

* GNSS input;
* map files;
* GPX files;
* waypoint data;
* configuration;
* filesystem results.

Parsers must validate:

* sizes;
* offsets;
* counts;
* read results;
* numeric ranges;
* binary structure;
* byte order.

Malformed input must not cause out-of-bounds memory or file access.

---

# 16. Testing Strategy

Portable core functionality is tested on the PC using deterministic input
(`tests/host`, run with `ctest --preset linux-gcc-test` or `sh tests/host/run.sh`; the code
runs under AddressSanitizer and UndefinedBehaviorSanitizer, and CI runs the suite on every
push). The platform layer is replaced by a fake filesystem with fault injection.
The list of host tests is in `docs/development.md`, section *Тестирование*; what each test covers is described
in the comment at the top of its `tests/host/test_*.c`.

Examples:

```text
recorded GNSS data
       |
       v
portable GNSS processing
       |
       v
expected navigation state
```

and:

```text
test map
    |
    v
portable map parser/renderer
    |
    v
expected result
```

Hardware testing remains necessary for:

* GNSS receiver behaviour;
* UART/SPI/DMA;
* microSD;
* display refresh;
* buttons;
* power consumption;
* low-power modes;
* wake-up behaviour.

The purpose of the PC environment is to detect algorithmic and data-processing errors before introducing hardware-specific variables.

---

# 17. Architectural Invariants

The following are architectural invariants of PurrGO:

1. PurrGO is an offline GNSS navigator/logger.
2. PurrGO does not implement turn-by-turn routing.
3. Portable application logic is kept independent of hardware.
4. PC and STM32 use the same portable core.
5. Hardware dependencies are isolated in platform adapters.
6. Maps are compiled on the PC and rendered on the device.
7. The STM32 map path does not perform general-purpose GIS processing.
8. Map data is spatially filtered before geometry is rendered.
9. Resource usage is bounded where practical.
10. Production map/navigation code does not depend on floating-point arithmetic.
11. Display and storage activity are independently controllable.
12. Binary map-format details are defined only by the V4 map specification.
