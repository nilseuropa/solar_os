cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(solaros_native_local_sync)
include(elf_loader)
project_elf(solaros_native_local_sync)
add_custom_command(OUTPUT solaros_native_local_sync.job.elf
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        solaros_native_local_sync.app.elf solaros_native_local_sync.job.elf
    DEPENDS elf)
add_custom_target(typed_elf ALL DEPENDS solaros_native_local_sync.job.elf)
