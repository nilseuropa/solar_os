cmake_minimum_required(VERSION 3.16)
if(IDF_TARGET STREQUAL "esp32p4" OR IDF_TARGET STREQUAL "esp32s31")
    if(NOT SOLAROS_FIRMWARE_PROJECT_DIR)
        get_filename_component(SOLAROS_FIRMWARE_PROJECT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
    endif()
    include($ENV{IDF_PATH}/tools/cmake/project.cmake)
    project(processor-himax)
    include("${SOLAROS_FIRMWARE_PROJECT_DIR}/cmake/solar_os_module_elf.cmake")
    solar_os_link_module_elf()
    include("${SOLAROS_FIRMWARE_PROJECT_DIR}/cmake/solar_os_native_sdk.cmake")
    solar_os_native_sdk(processor-himax.app.elf processor-himax.library.elf
        SOURCE_ROOT "${SOLAROS_FIRMWARE_PROJECT_DIR}/include")
    return()
endif()
project(solaros_himax_processor NONE)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
if(NOT SOLAROS_FIRMWARE_PROJECT_DIR)
    get_filename_component(SOLAROS_FIRMWARE_PROJECT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
endif()
set(SOLAROS_HIMAX_ENVIRONMENT "seeed_sensecap_watcher" CACHE STRING "ESP32-S3 SDK environment")
add_custom_target(typed_elf ALL
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/build.py"
        --environment "${SOLAROS_HIMAX_ENVIRONMENT}" --output "${CMAKE_CURRENT_BINARY_DIR}"
        --firmware-project "${SOLAROS_FIRMWARE_PROJECT_DIR}"
    VERBATIM)
