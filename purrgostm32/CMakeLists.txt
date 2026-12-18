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

# Шаг 9.1.1: общее портативное ядро (src/core, то же, что у PC-эмулятора и старой прошивки). Модули и настройки берутся из
# корня репозитория. Пока ни один вызов ядра в код не добавлен: линкер (--gc-sections) его выбрасывает, размер прошивки
# не меняется. Предупреждения ядра: -DPURRGO_WERROR=ON превращает их в ошибки (как в CI старой прошивки).
set(PURRGO_ROOT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/..)
list(APPEND CMAKE_MODULE_PATH ${PURRGO_ROOT_DIR}/cmake)

# Уровень лога ядра PURRGO_LOG_LEVEL (include/purrgo/logger.h): 0 NONE, 1 ERROR, 2 WARN, 3 INFO, 4 DEBUG. Пусто - по типу
# сборки: Release -> 1, остальное -> 4 (как в корневом CMakeLists.txt).
set(PURRGO_LOG_LEVEL "" CACHE STRING "Core log level 0..4 (empty = auto by build type)")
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
message(STATUS "PurrGO core log level: ${_purrgo_log_level}")

# Отключение SWD перед Stop 2 (App/Inc/drv/swd_gate.h). Пусто - по типу сборки: Debug 0 (отладка из IDE), остальные 1.
set(PURRGO_SWD_OFF_IN_STOP "" CACHE STRING "Switch SWD off before Stop 2: 0, 1 (empty = auto by build type)")
if("${PURRGO_SWD_OFF_IN_STOP}" STREQUAL "")
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
        set(_purrgo_swd_off 0)
    else()
        set(_purrgo_swd_off 1)
    endif()
else()
    if(NOT PURRGO_SWD_OFF_IN_STOP MATCHES "^[01]$")
        message(FATAL_ERROR "PURRGO_SWD_OFF_IN_STOP must be 0 or 1 (got '${PURRGO_SWD_OFF_IN_STOP}')")
    endif()
    set(_purrgo_swd_off ${PURRGO_SWD_OFF_IN_STOP})
endif()
message(STATUS "PurrGO SWD off in Stop 2: ${_purrgo_swd_off}")

include(PurrgoWarnings)
include(PurrgoVersion)   # purrgo_version.h для загрузочного баннера ядра
add_subdirectory(${PURRGO_ROOT_DIR}/src/core ${CMAKE_BINARY_DIR}/purrgo_core)
target_compile_definitions(purrgo_core PUBLIC PURRGO_LOG_LEVEL=${_purrgo_log_level})

# Шаг 9.1.2: FatFs R0.16 лежит в этом проекте (Middlewares/FatFs, копия из старого проекта; ffconf.h там же: FF_CODE_PAGE 866,
# LFN в UTF-8, один том). Интерфейс диска disk_* реализует App/Src/drv/sd_drv.c, get_fattime() - App/Src/port/fattime.c.
set(PURRGO_FATFS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/Middlewares/FatFs)

# Add sources to executable
target_sources(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user sources here
    App/Src/drv/batt_adc.c
    App/Src/drv/buttons.c
    App/Src/drv/reset_guard.c
    App/Src/drv/buzzer.c
    App/Src/app/app_main.c
    App/Src/drv/clock.c
    App/Src/drv/eink.c
    App/Src/drv/gnss_link.c
    App/Src/drv/gnss_power.c
    App/Src/drv/gnss_session.c
    App/Src/drv/hat_power.c
    App/Src/drv/key_logic.c
    App/Src/drv/loadmon.c
    App/Src/drv/log.c
    App/Src/drv/sd_drv.c
    App/Src/drv/stackmon.c
    App/Src/drv/swd_gate.c
    App/Src/drv/sd_spi.c
    App/Src/drv/timebase.c
    App/Src/drv/watchdog.c

    # FatFs R0.16 (сторонний код, предупреждений проекта не получает).
    ${PURRGO_FATFS_DIR}/ff.c
    ${PURRGO_FATFS_DIR}/ffsystem.c
    ${PURRGO_FATFS_DIR}/ffunicode.c
)

# Шаг 9.1.3: App/Src/port - реализации интерфейсов ядра (include/purrgo/*_hal.h и др.). Предупреждения проекта, как у ядра.
set(PURRGO_PORT_SOURCES
    App/Src/port/display_hal.c
    App/Src/port/fattime.c
    App/Src/port/fs_cache.c
    App/Src/port/fs_hal.c
    App/Src/port/gnss_io.c
    App/Src/port/logger.c
    App/Src/port/node_control.c
    App/Src/port/power.c
    App/Src/port/sound.c
    App/Src/port/system_time.c
)
target_sources(${CMAKE_PROJECT_NAME} PRIVATE ${PURRGO_PORT_SOURCES})
purrgo_sources_warnings(${PURRGO_PORT_SOURCES})

# Add include paths
target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user defined include paths
    App/Inc/drv
    App/Inc/app
    App/Inc/port
    ${PURRGO_FATFS_DIR}
)

# Шаг 7.2: линкер-скрипт с секцией .sram4 (буфер приёма GNSS для LPDMA1). Файл, который генерирует CubeMX
# (STM32U585xx_FLASH.ld), перезаписывается при каждой генерации, поэтому путь подменяется здесь, а не в cmake/gcc-arm-none-eabi.cmake.
string(REPLACE "STM32U585xx_FLASH.ld" "STM32U585xx_PURRGO.ld" CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS}")

# Шаг 6.2: E-Ink, библиотека epd4g (third_party/epd4g, как в старом проекте). INTERFACE-библиотека: её исходники
# компилируются в этом таргете и видят main.h, HAL, hspi1 и метки EINK_* из CubeMX.
set(EPD4G_PORT_STM32_HAL ON)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../third_party/epd4g ${CMAKE_BINARY_DIR}/epd4g)

# Шаг 9.1.10: пункт SD LOG меню CONFIG есть только в Debug (запись лога на SD, port/logger.c, есть только там). В общем ядре по
# умолчанию пункт на месте (эмулятор, старая прошивка); здесь он убирается в Release.
target_compile_definitions(purrgo_core PUBLIC PURRGO_MENU_SD_LOG=$<IF:$<CONFIG:Debug>,1,0>)

# Шаг 9.1.14: буфер GPX 4 КБ вместо 1 КБ. В режиме трекера карта включается по сроку синхронизации (раз в минуту), а не по
# заполнению буфера на каждой третьей точке.
target_compile_definitions(purrgo_core PUBLIC PURRGO_GPX_BUFFER_SIZE=4096)

# Шаг 9.1.15: в навигации файл трека тоже закрывается между записями, карта не стоит под питанием.
target_compile_definitions(purrgo_core PUBLIC PURRGO_TRACK_SD_RELEASE_ALWAYS=1)

# Add project symbols (macros)
target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user defined symbols
    EPD4G_USER_CONFIG="epd4g_cfg.h"
    # Шаг 9.1.7: 1-bit режим дисплея: только белый (3) -> белый, любой серый -> чёрный (как в старом проекте: меню и
    # экран выключения рисуются двумя цветами). Библиотека по умолчанию считает белым и светло-серый (порог 2).
    EPD4G_BW_THRESHOLD=3
    # Шаг 9.1.5a: запись лога на SD (port/logger.c) есть только в сборке Debug.
    PURRGO_SD_LOG=$<IF:$<CONFIG:Debug>,1,0>
    # Отключение SWD перед Stop 2 (swd_gate.h).
    PURRGO_SWD_OFF_IN_STOP=${_purrgo_swd_off}
)

# Remove wrong libob.a library dependency when using cpp files
list(REMOVE_ITEM CMAKE_C_IMPLICIT_LINK_LIBRARIES ob)

# Add linked libraries
target_link_libraries(${CMAKE_PROJECT_NAME}
    stm32cubemx
    purrgo_core
    epd4g

    # Add user defined libraries
)
