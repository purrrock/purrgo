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
set(CMAKE_PROJECT_NAME power-bench)

# Enable compile command to ease indexing with e.g. clangd
set(CMAKE_EXPORT_COMPILE_COMMANDS TRUE)

# Core project settings
project(${CMAKE_PROJECT_NAME})
message("Build type: " ${CMAKE_BUILD_TYPE})

# Enable CMake support for ASM and C languages
enable_language(C ASM)

# Свой linker-скрипт: RAM ограничена первыми 64 КБ SRAM1 (стек там же),
# чтобы в Stop можно было отключать удержание остальной SRAM.
string(REPLACE "STM32U585xx_FLASH.ld" "STM32U585xx_BENCH.ld" CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS}")

# Create an executable object type
add_executable(${CMAKE_PROJECT_NAME})

# Add STM32CubeMX generated sources
add_subdirectory(cmake/stm32cubemx)

# Link directories setup
target_link_directories(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user defined library search paths
)

# Add sources to executable
target_sources(${CMAKE_PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../App/Src/bench_main.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../App/Src/bench_clock.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../App/Src/bench_work.c
)

# Add include paths
target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../App/Inc
)

# Add project symbols (macros)
# Параметры замера: cmake -DBENCH_STEP_SECONDS=30 -DBENCH_ONLY_STEP=20 ...
set(BENCH_STEP_SECONDS 10 CACHE STRING "Длительность шага, с")
set(BENCH_ONLY_STEP -1 CACHE STRING "Гонять только этот шаг (-1 = все)")
set(BENCH_REPEAT 1 CACHE STRING "Повторять цикл")
target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE
    BENCH_STEP_SECONDS=${BENCH_STEP_SECONDS}U
    BENCH_ONLY_STEP=${BENCH_ONLY_STEP}
    BENCH_REPEAT=${BENCH_REPEAT}
)

# Remove wrong libob.a library dependency when using cpp files
list(REMOVE_ITEM CMAKE_C_IMPLICIT_LINK_LIBRARIES ob)

# Add linked libraries
target_link_libraries(${CMAKE_PROJECT_NAME}
    stm32cubemx

    # Add user defined libraries
)
