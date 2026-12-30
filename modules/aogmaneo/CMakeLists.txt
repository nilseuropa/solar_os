cmake_minimum_required(VERSION 3.16)
if(IDF_TARGET STREQUAL "esp32p4" OR IDF_TARGET STREQUAL "esp32s31")
    if(NOT SOLAROS_FIRMWARE_PROJECT_DIR)
        get_filename_component(SOLAROS_FIRMWARE_PROJECT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
    endif()
    include($ENV{IDF_PATH}/tools/cmake/project.cmake)
    project(solaros_aogmaneo_library)
    include("${SOLAROS_FIRMWARE_PROJECT_DIR}/cmake/solar_os_riscv_cxx_module.cmake")
    solar_os_link_riscv_cxx_module(aogmaneo.library.elf)
    return()
endif()
project(solaros_aogmaneo_library NONE)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
if(NOT SOLAROS_FIRMWARE_PROJECT_DIR)
    get_filename_component(SOLAROS_FIRMWARE_PROJECT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
endif()
set(SOLAROS_AOGMANEO_ENVIRONMENT "esp32_s3_devkitc1_n16r8" CACHE STRING "ESP32-S3 SDK environment")
add_custom_target(typed_elf ALL
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/build.py"
        --firmware-project "${SOLAROS_FIRMWARE_PROJECT_DIR}"
        --environment "${SOLAROS_AOGMANEO_ENVIRONMENT}" --output "${CMAKE_CURRENT_BINARY_DIR}"
    VERBATIM)
