# Host-тесты ядра (PC). Подключаются из корня при -DPURRGO_BUILD_TESTS=ON.
# Каждый test_*.c - отдельный исполняемый файл и отдельный тест ctest.
# Платформенный слой подменяется: ФС - tests/host/fake_fs.c (с внедрением сбоев),
# хуки выключения - tests/host/fake_power.c,
# дисплей и логгер - PC-реализации.

# Host-тесты логгера считают точки в GPX и порядок тегов в <extensions>, поэтому ядру
# для них нужна обычная (не диагностическая) запись трека. Значение по умолчанию в
# src/core/nav/track_logger.c может быть временно переключено на 1 для полевого теста, а
# макрос не виден в TU тестов, поэтому задаём его явно. test_track_diag включает
# track_logger.c в себя с PURRGO_TRACK_DIAG=1 и от этой настройки не зависит.
if(NOT PURRGO_TRACK_DIAG)
    target_compile_definitions(purrgo_core PRIVATE PURRGO_TRACK_DIAG=0)
endif()

file(GLOB PURRGO_HOST_TESTS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/test_*.c")

foreach(test_src IN LISTS PURRGO_HOST_TESTS)
    get_filename_component(test_name ${test_src} NAME_WE)
    add_executable(${test_name}
        ${test_src}
        ${CMAKE_CURRENT_SOURCE_DIR}/fake_fs.c
        ${CMAKE_CURRENT_SOURCE_DIR}/fake_power.c
        ${PROJECT_SOURCE_DIR}/src/platform/pc/display_hal.c
        ${PROJECT_SOURCE_DIR}/src/platform/pc/render_prof_pc.c
        ${PROJECT_SOURCE_DIR}/src/platform/pc/purrgo_logger.c)
    target_include_directories(${test_name} PRIVATE
        ${PROJECT_SOURCE_DIR}/include
        ${PROJECT_SOURCE_DIR}/src/core
        ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_definitions(${test_name} PRIVATE
        TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
    purrgo_target_warnings(${test_name})
    purrgo_target_map(${test_name})
    target_link_libraries(${test_name} PRIVATE purrgo_core m)
    add_test(NAME ${test_name} COMMAND ${test_name}
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
endforeach()

# test_gfx_line_equiv сравнивает ускоренные линии с прежней реализацией (gfx_line_ref.c).
if(TARGET test_gfx_line_equiv)
    target_sources(test_gfx_line_equiv PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/gfx_line_ref.c)
endif()

# test_sd_spi проверяет протокол microSD в SPI-режиме (HAL-независимый модуль прошивки
# purrgostm32, App/Src/drv/sd_spi.c) на программной модели карты.
if(TARGET test_sd_spi)
    target_sources(test_sd_spi PRIVATE
        ${PROJECT_SOURCE_DIR}/purrgostm32/App/Src/drv/sd_spi.c)
    target_include_directories(test_sd_spi PRIVATE
        ${PROJECT_SOURCE_DIR}/purrgostm32/App/Inc/drv)
endif()

# Host-тесты драйверов и портов прошивки (key_logic, gnss_link, gnss_session, fs_hal на образе FAT16)
# лежат в purrgostm32/tests и запускаются purrgostm32/tests/run.sh (им нужны mkfs.vfat и mtools).
