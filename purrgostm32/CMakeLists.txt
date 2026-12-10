cmake_minimum_required(VERSION 3.22)

#
# This file is generated only once,
# and is not re-generated if converter is called multiple times.
#
# User is free to modify the file as much as necessary
#

# Setup compiler settings
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)


# Define the build type
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Debug")
endif()

# Set the project name
set(CMAKE_PROJECT_NAME purrgostm32)

# Enable compile command to ease indexing with e.g. clangd
set(CMAKE_EXPORT_COMPILE_COMMANDS TRUE)

# Core project settings
project(${CMAKE_PROJECT_NAME})
message("Build type: " ${CMAKE_BUILD_TYPE})

# Enable CMake support for ASM and C languages
enable_language(C ASM)

# Create an executable object type
add_executable(${CMAKE_PROJECT_NAME})

# Add STM32CubeMX generated sources
add_subdirectory(cmake/stm32cubemx)

# Link directories setup
target_link_directories(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user defined library search paths
)

# FatFs из старого проекта (ffconf.h там же: FF_CODE_PAGE 866, LFN в UTF-8, один том)
set(PURRGO_OLD_FATFS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../stm32/port/storage/fatfs)

# Add sources to executable
target_sources(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user sources here
    App/Src/battery.c
    App/Src/buzzer.c
    App/Src/clkdump.c
    App/Src/clock.c
    App/Src/clock_test.c
    App/Src/eink_selftest.c
    App/Src/gnss_cycle.c
    App/Src/gnss_duty.c
    App/Src/gnss_power.c
    App/Src/gnss_probe.c
    App/Src/hat_power.c
    App/Src/log.c
    App/Src/sd_drv.c
    App/Src/sd_selftest.c
    App/Src/sd_spi.c
    App/Src/timebase.c
    App/Src/ubx.c
    App/Src/watchdog.c

    # Шаг 5.2: FatFs R0.16 пока берём из старого проекта (одна копия, 24 тыс. строк). Переезд в этот проект - шаг 9.1.
    ${PURRGO_OLD_FATFS_DIR}/ff.c
    ${PURRGO_OLD_FATFS_DIR}/ffsystem.c
    ${PURRGO_OLD_FATFS_DIR}/ffunicode.c
)

# Add include paths
target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user defined include paths
    App/Inc
    ${PURRGO_OLD_FATFS_DIR}
)

# Шаг 7.2: линкер-скрипт с секцией .sram4 (буфер приёма GNSS для LPDMA1). Файл, который генерирует CubeMX
# (STM32U585xx_FLASH.ld), перезаписывается при каждой генерации, поэтому путь подменяется здесь, а не в cmake/gcc-arm-none-eabi.cmake.
string(REPLACE "STM32U585xx_FLASH.ld" "STM32U585xx_PURRGO.ld" CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS}")

# Шаг 6.2: E-Ink, библиотека epd4g (third_party/epd4g, как в старом проекте). INTERFACE-библиотека: её исходники
# компилируются в этом таргете и видят main.h, HAL, hspi1 и метки EINK_* из CubeMX.
set(EPD4G_PORT_STM32_HAL ON)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../third_party/epd4g ${CMAKE_BINARY_DIR}/epd4g)

# Add project symbols (macros)
target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user defined symbols
    EPD4G_USER_CONFIG="epd4g_cfg.h"
)

# Remove wrong libob.a library dependency when using cpp files
list(REMOVE_ITEM CMAKE_C_IMPLICIT_LINK_LIBRARIES ob)

# Add linked libraries
target_link_libraries(${CMAKE_PROJECT_NAME}
    stm32cubemx
    epd4g

    # Add user defined libraries
)
