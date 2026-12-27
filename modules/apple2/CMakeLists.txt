cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(solaros_native_apple2)

if(IDF_VERSION_MAJOR GREATER_EQUAL 6)
    include(../../cmake/solar_os_module_elf.cmake)
    solar_os_link_module_elf(TYPED_APP)
    return()
endif()

# Xtensa ld can abort when asked to strip this shared ELF during linking.
# Keep the native app link flags and strip the linked image in a separate step.
idf_build_set_property(COMPILE_OPTIONS
    "-nostartfiles;-nostdlib;-fPIC;-fvisibility=hidden;-Dmain=app_main" APPEND)
set(elf_app "${CMAKE_PROJECT_NAME}.app.elf")
set(elf_linked "${CMAKE_PROJECT_NAME}.unstripped.elf")
add_custom_command(OUTPUT "${elf_app}"
    BYPRODUCTS "${elf_linked}"
    COMMAND ${CMAKE_C_COMPILER} -nostartfiles -nostdlib -fPIC -shared -e app_main
        -fdata-sections -ffunction-sections -fvisibility=hidden -Wl,--gc-sections
        esp-idf/main/libmain.a -Wl,--undefined=solar_os_native_app_manifest -lgcc
        -o "${elf_linked}"
    COMMAND ${CMAKE_STRIP} --strip-unneeded --remove-section=.comment
        --remove-section=.got.loc --remove-section=.dynamic --remove-section=.xt.lit
        --remove-section=.xt.prop --remove-section=.xtensa.info
        -o "${elf_app}" "${elf_linked}"
    DEPENDS idf::main
    VERBATIM)
add_custom_target(elf ALL DEPENDS "${elf_app}")
add_custom_target(typed_elf ALL DEPENDS "${elf_app}")
