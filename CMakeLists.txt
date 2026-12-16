cmake_minimum_required(VERSION 3.22)

# ==============================================================================
# PurrGO - корневая сборка: PC-эмулятор, host-тесты и портативное ядро.
#
# Прошивка STM32U585 здесь НЕ собирается: она живёт в purrgostm32/ (проект
# STM32CubeMX, свой CMakeLists.txt и пресеты Debug / Release) и подключает
# общее ядро src/core из корня репозитория:
#
#   cd purrgostm32 && cmake --preset Release && cmake --build --preset Release
#
# Конфигурация PC-сборки выбирается CMake-пресетом (см. CMakePresets.json):
#
#   win-mingw-debug / win-mingw-release  - PC-эмулятор, Windows (MSYS2 ucrt64)
#   linux-gcc-debug / linux-gcc-release  - PC-эмулятор, Linux
#   linux-gcc-test                       - host-тесты ядра (ASan + UBSan)
#   macos-debug     / macos-release      - PC-эмулятор, macOS (Intel и Apple Silicon)
#   web-release                          - PC-эмулятор в браузере (Emscripten)
# ==============================================================================

# Тип сборки по умолчанию для одноконфигурационных генераторов.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type")
endif()

# compile_commands.json для clangd / IntelliSense.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

project(purrgo LANGUAGES C)

message(STATUS "PurrGO (PC), build type: ${CMAKE_BUILD_TYPE}")

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# Уровень логирования PURRGO_LOG_LEVEL (см. include/purrgo/logger.h):
#   0 NONE, 1 ERROR, 2 WARN, 3 INFO, 4 DEBUG.
# Пусто - автоматически: Release и MinSizeRel -> 1 (ERROR), остальное -> 4 (DEBUG).
# Пример: cmake --preset linux-gcc-release -DPURRGO_LOG_LEVEL=3
# Прошивка (purrgostm32/CMakeLists.txt) считает уровень по тому же правилу, флаг -DPURRGO_LOG_LEVEL=N работает и там.
set(PURRGO_LOG_LEVEL "" CACHE STRING "Log level 0..4 (empty = auto by build type)")
if("${PURRGO_LOG_LEVEL}" STREQUAL "")
    if(CMAKE_BUILD_TYPE MATCHES "^(Release|MinSizeRel)$")
        set(_purrgo_log_level 1)
    else()
        set(_purrgo_log_level 4)
    endif()
else()
    if(NOT PURRGO_LOG_LEVEL MATCHES "^[0-4]$")
        message(FATAL_ERROR "PURRGO_LOG_LEVEL must be 0..4 (got '${PURRGO_LOG_LEVEL}')")
    endif()
    set(_purrgo_log_level ${PURRGO_LOG_LEVEL})
endif()
add_compile_definitions(PURRGO_LOG_LEVEL=${_purrgo_log_level})

# Лог событий ввода: "BUTTON ..." и "Sound: CLICK" (см. include/purrgo/logger.h). По умолчанию OFF.
option(PURRGO_LOG_INPUT "Log button events and the click sound" OFF)
if(PURRGO_LOG_INPUT)
    add_compile_definitions(PURRGO_LOG_INPUT=1)
endif()

# Диагностическая запись трека для полевой сверки фильтров (см. docs/development.md, раздел «Полевой тест фильтров трека»):
# в GPX пишется каждая эпоха GNSS с маской pg:rej (какие фильтры отбросили бы точку).
# ~0,9 МБ/ч, для штатной работы выключено. Host-тесты рассчитаны на OFF (в ON часть тестов
# логгера, считающих точки в файле, ожидаемо не проходит: пишутся все эпохи).
# Пример: cmake --preset linux-gcc-release -DPURRGO_TRACK_DIAG=ON (только PC-сборка; в purrgostm32 не подключается)
option(PURRGO_TRACK_DIAG "Track logger diagnostic mode: log every GNSS epoch with filter reasons" OFF)
if(PURRGO_TRACK_DIAG)
    add_compile_definitions(PURRGO_TRACK_DIAG=1)
endif()

# Host-тесты рассчитаны на идеальный делитель батареи 1 МОм + 1 МОм без поправки
# (см. tests/host/test_power_source.c). Фактические значения под конкретную плату
# (PURRGO_HW_BATT_DIV_R_*, PURRGO_HW_BATT_CAL_PERMILLE в hardware_config.h) на
# результат тестов влиять не должны, поэтому в пресете linux-gcc-test они
# подменяются идеальными. Прошивка и эмулятор эту опцию не используют.
option(PURRGO_BATT_IDEAL_DIVIDER "Use ideal 1M+1M battery divider (host tests only)" OFF)
if(PURRGO_BATT_IDEAL_DIVIDER)
    add_compile_definitions(
        PURRGO_HW_BATT_DIV_R_TOP_OHM=1000000u
        PURRGO_HW_BATT_DIV_R_BOTTOM_OHM=1000000u
        PURRGO_HW_BATT_CAL_PERMILLE=1000u)
endif()
message(STATUS "PurrGO log level: ${_purrgo_log_level}")

# Опции эмуляции GNSS (в прошивке мок не используется).
option(USE_MOCK_GNSS "Enable mock GNSS data generator" ON)
if(USE_MOCK_GNSS)
    add_compile_definitions(USE_MOCK_GNSS)
    # Стартовая точка mock (по умолчанию - Беларусь, 150 м). Пример для берега
    # Мёртвого моря: -DPURRGO_MOCK_LAT_1E7=315590000 -DPURRGO_MOCK_LON_1E7=354731666
    # -DPURRGO_MOCK_ALT_M=-430
    foreach(_mock_var PURRGO_MOCK_LAT_1E7 PURRGO_MOCK_LON_1E7 PURRGO_MOCK_ALT_M)
        set(${_mock_var} "" CACHE STRING "Override mock GNSS start value (empty = default)")
        if(NOT "${${_mock_var}}" STREQUAL "")
            add_compile_definitions(${_mock_var}=${${_mock_var}})
        endif()
    endforeach()
endif()

# Опции сборки.
#   PURRGO_BUILD_EMULATOR - собирать SDL2-эмулятор (нужен SDL2); без него можно
#                           собрать ядро и host-тесты.
#   PURRGO_BUILD_TESTS    - host-тесты (tests/host), запуск через ctest.
#   PURRGO_SANITIZE       - ASan + UBSan для ядра и тестов (GCC/Clang).
option(PURRGO_BUILD_EMULATOR "Build the SDL2 PC emulator" ON)
option(PURRGO_BUILD_TESTS    "Build host unit tests" OFF)
option(PURRGO_SANITIZE       "Enable AddressSanitizer + UndefinedBehaviorSanitizer" OFF)

if(PURRGO_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

include(cmake/PurrgoWarnings.cmake)
include(cmake/PurrgoMap.cmake)
include(cmake/PurrgoVersion.cmake)   # PURRGO_VERSION, purrgo_version.h для загрузочного баннера

# ==============================================================================
# Общая часть: портативное ядро
# ==============================================================================

add_subdirectory(src/core)      # purrgo_core

# ==============================================================================
# PC-платформа (прошивка собирается отдельно, из purrgostm32/)
# ==============================================================================

add_subdirectory(src/platform/pc)   # purrgo_platform_pc
if(PURRGO_BUILD_EMULATOR)
    add_subdirectory(emulator) # purrgo_emulator
endif()
if(PURRGO_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests/host)
endif()
