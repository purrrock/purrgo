# Тулчейн прошивки STM32U585 для сборки из корня репозитория.
#
# Тонкая обёртка над файлом, который генерирует STM32CubeMX
# (stm32/cmake/gcc-arm-none-eabi.cmake): флаги MCU
# (Cortex-M33, FPU), оптимизации и т.д. по-прежнему берутся оттуда и
# обновляются при перегенерации CubeMX.
#
# CubeMX-файл рассчитан на то, что корень CMake-проекта == папка CubeMX-проекта,
# поэтому здесь исправляются две вещи, зависящие от этого предположения:
#   1. путь к linker script (-T ".../STM32U585xx_FLASH.ld");
#   2. имя map-файла (CMAKE_PROJECT_NAME на момент чтения тулчейна ещё не задан).
#
# Кроме того, CubeMX перезаписывает STM32U585xx_FLASH.ld при каждой генерации,
# поэтому собирается его копия STM32U585xx_PURRGO.ld с пользовательской секцией
# .sram4 (LPDMA1 видит только SRAM4). Подмена имени - ниже.
#
# Важно: stm32/cmake/gcc-arm-none-eabi.cmake и starm-clang.cmake генерирует CubeMX,
# в них остаётся -T STM32U585xx_FLASH.ld (без .sram4). Править их вручную нельзя
# (перезапишутся), поэтому прошивка собирается только пресетами из корня репозитория
# (stm32u5-*), а stm32/CMakePresets.json (сборка из папки CubeMX-проекта) - лишь
# запасной вариант: там нет секции .sram4 из STM32U585xx_PURRGO.ld.

get_filename_component(PURRGO_CUBEMX_DIR
    "${CMAKE_CURRENT_LIST_DIR}/../../stm32" ABSOLUTE)

include("${PURRGO_CUBEMX_DIR}/cmake/gcc-arm-none-eabi.cmake")

string(REPLACE "${CMAKE_SOURCE_DIR}/" "${PURRGO_CUBEMX_DIR}/"
    CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS}")

string(REPLACE "STM32U585xx_FLASH.ld" "STM32U585xx_PURRGO.ld"
    CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS}")

string(REGEX REPLACE "-Wl,-Map=[^ ]*"
    "-Wl,-Map=\"${CMAKE_BINARY_DIR}/PurrGO_STM32U5.map\""
    CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS}")
