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
    target_link_libraries(${test_name} PRIVATE purrgo_core minmea m)
    add_test(NAME ${test_name} COMMAND ${test_name}
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
endforeach()

# test_gfx_line_equiv сравнивает ускоренные линии с прежней реализацией (gfx_line_ref.c).
if(TARGET test_gfx_line_equiv)
    target_sources(test_gfx_line_equiv PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/gfx_line_ref.c)
endif()

# test_fs_cache_stm32 проверяет кэш секторов и read-ahead прошивочного fs_hal_stm32.c на заглушке
# FatFs (tests/host/ff_stub). Файл теста назван не test_*.c: ему нужен свой fs_hal, а не fake_fs.
add_executable(test_fs_cache_stm32
    ${CMAKE_CURRENT_SOURCE_DIR}/fs_cache_stm32_check.c
    ${PROJECT_SOURCE_DIR}/stm32/port/storage/fs_hal_stm32.c
    ${PROJECT_SOURCE_DIR}/src/platform/pc/purrgo_logger.c
    ${PROJECT_SOURCE_DIR}/src/platform/pc/render_prof_pc.c)
target_include_directories(test_fs_cache_stm32 PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/ff_stub
    ${PROJECT_SOURCE_DIR}/include
    ${PROJECT_SOURCE_DIR}/src/core
    ${CMAKE_CURRENT_SOURCE_DIR})
purrgo_target_warnings(test_fs_cache_stm32)
target_link_libraries(test_fs_cache_stm32 PRIVATE purrgo_core m)
add_test(NAME test_fs_cache_stm32 COMMAND test_fs_cache_stm32
         WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})

# test_sd_spi проверяет протокол microSD в SPI-режиме (HAL-независимый модуль
# прошивки U585) на программной модели карты.
if(TARGET test_sd_spi)
    target_sources(test_sd_spi PRIVATE
        ${PROJECT_SOURCE_DIR}/stm32/port/storage/sd_spi.c)
    target_include_directories(test_sd_spi PRIVATE
        ${PROJECT_SOURCE_DIR}/stm32/port/storage)
endif()

# test_sd_power проверяет последовательность питания microSD (HAL-независимый
# модуль прошивки U585): порядок включения/выключения, паузу без питания, режим без ключа.
if(TARGET test_sd_power)
    target_sources(test_sd_power PRIVATE
        ${PROJECT_SOURCE_DIR}/stm32/port/storage/sd_power.c)
    target_include_directories(test_sd_power PRIVATE
        ${PROJECT_SOURCE_DIR}/stm32/port/storage)
endif()

# test_gnss_diag проверяет разбор NMEA и определение состояния связи с GNSS
# (HAL-независимый модуль прошивки STM32).
if(TARGET test_gnss_diag)
    target_sources(test_gnss_diag PRIVATE
        ${PROJECT_SOURCE_DIR}/stm32/port/gnss/gnss_diag.c)
    target_include_directories(test_gnss_diag PRIVATE
        ${PROJECT_SOURCE_DIR}/stm32/port/gnss)
endif()

# test_gnss_link проверяет поиск скорости UART и смену скорости GNSS-модуля
# (HAL-независимый модуль прошивки STM32, использует gnss_diag).
if(TARGET test_gnss_link)
    target_sources(test_gnss_link PRIVATE
        ${PROJECT_SOURCE_DIR}/stm32/port/gnss/gnss_link.c
        ${PROJECT_SOURCE_DIR}/stm32/port/gnss/gnss_diag.c)
    target_include_directories(test_gnss_link PRIVATE
        ${PROJECT_SOURCE_DIR}/stm32/port/gnss)
endif()

# test_display_eink проверяет очередь обновлений E-Ink (display_eink.c) поверх
# настоящей библиотеки epd4g и модели панели; HAL подменяют заглушки stm32_shim.

if(TARGET test_display_eink)
    set(EPD4G_DIR ${PROJECT_SOURCE_DIR}/third_party/epd4g)
    if(EXISTS ${EPD4G_DIR}/src/epd4g.c)
        target_sources(test_display_eink PRIVATE
            ${PROJECT_SOURCE_DIR}/stm32/port/display/display_eink.c
            ${CMAKE_CURRENT_SOURCE_DIR}/fake_hat_power.c
            ${EPD4G_DIR}/src/epd4g.c
            ${EPD4G_DIR}/src/epd4g_fb.c)
        target_include_directories(test_display_eink PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/stm32_shim
            ${PROJECT_SOURCE_DIR}/stm32/port/display
            ${EPD4G_DIR}/include)
        target_compile_definitions(test_display_eink PRIVATE EPD4G_BW_THRESHOLD=3)
    else()
        message(WARNING "third_party/epd4g не найден: test_display_eink пропущен")
        set_target_properties(test_display_eink PROPERTIES EXCLUDE_FROM_ALL TRUE)
        set_tests_properties(test_display_eink PROPERTIES DISABLED TRUE)
    endif()
endif()

# eink_selftest_host прогоняет встроенный самотест частичного обновления
# (stm32/port/hwtest/eink_test.c) на модели 1-bit контроллера панели и сверяет
# картинку на «стекле» с framebuffer'ом. 
if(EXISTS ${EPD4G_DIR}/src/epd4g.c)
    add_executable(eink_selftest_host
        ${CMAKE_CURRENT_SOURCE_DIR}/eink_selftest_host.c
        ${PROJECT_SOURCE_DIR}/stm32/port/hwtest/eink_test.c
        ${PROJECT_SOURCE_DIR}/stm32/port/display/display_stm32.c
        ${PROJECT_SOURCE_DIR}/stm32/port/display/display_eink.c
        ${CMAKE_CURRENT_SOURCE_DIR}/fake_hat_power.c
        ${EPD4G_DIR}/src/epd4g.c
        ${EPD4G_DIR}/src/epd4g_fb.c
        ${PROJECT_SOURCE_DIR}/src/platform/pc/purrgo_logger.c)
    target_include_directories(eink_selftest_host PRIVATE
        ${PROJECT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/stm32_shim
        ${PROJECT_SOURCE_DIR}/stm32/port/hwtest
        ${PROJECT_SOURCE_DIR}/stm32/port/display
        ${EPD4G_DIR}/include)
    target_compile_definitions(eink_selftest_host PRIVATE EPD4G_BW_THRESHOLD=3 PURRGO_EINK_TEST_SCENES=0xFFU)
    target_link_options(eink_selftest_host PRIVATE -Wl,--wrap=display_set_mode)
    purrgo_target_warnings(eink_selftest_host)
    purrgo_target_map(eink_selftest_host)
    target_link_libraries(eink_selftest_host PRIVATE purrgo_core m)
    add_test(NAME eink_selftest_host COMMAND eink_selftest_host 1
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    # Реальная панель меняет плоскости RAM ролями после обновления (модель 2): нужна версия
    # epd4g с EPD4G_BW_RESYNC, иначе в сценах 1-bit остаются следы предыдущих кадров.
    add_test(NAME eink_selftest_host_swap COMMAND eink_selftest_host 2
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
endif()
