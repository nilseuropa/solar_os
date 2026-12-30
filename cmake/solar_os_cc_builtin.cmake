# Optional firmware deployment of the same compiler and command as the ELFs.
function(solar_os_link_builtin_cc target)
    if(NOT SOLAROS_TINYCC_DIR)
        if(DEFINED ENV{SOLAROS_TINYCC_DIR})
            set(SOLAROS_TINYCC_DIR "$ENV{SOLAROS_TINYCC_DIR}")
        else()
            get_filename_component(SOLAROS_TINYCC_DIR "${SOLAR_OS_PROJECT_DIR}/../solaros-tinycc" ABSOLUTE)
        endif()
    endif()
    set(cc_source "${SOLAROS_TINYCC_DIR}/compiler")
    if(NOT EXISTS "${cc_source}/native_build.py")
        message(FATAL_ERROR "The cc group requires the solaros-tinycc checkout; set SOLAROS_TINYCC_DIR")
    endif()
    set(cc_output "${CMAKE_BINARY_DIR}/tinycc")
    file(GLOB cc_inputs CONFIGURE_DEPENDS
        "${cc_source}/*.c" "${cc_source}/*.h" "${cc_source}/*.py" "${cc_source}/*.json")
    file(GLOB_RECURSE cc_extra_inputs CONFIGURE_DEPENDS
        "${cc_source}/include/*.h" "${cc_source}/sdk/*.h" "${cc_source}/examples/*.c")
    file(GLOB cc_headers CONFIGURE_DEPENDS
        "${SOLAR_OS_PROJECT_DIR}/include/solar_os_native*.h"
        "${SOLAR_OS_PROJECT_DIR}/include/solar_os_*_types_v1.h"
        "${SOLAR_OS_PROJECT_DIR}/include/solar_os_key_codes.h"
        "${SOLAR_OS_PROJECT_DIR}/include/solar_os_robot*.h")
    add_custom_command(OUTPUT "${cc_output}/libsolar_os_cc.a"
        COMMAND "${CMAKE_COMMAND}" -E env "SOLAROS_FIRMWARE_PROJECT_DIR=${SOLAR_OS_PROJECT_DIR}"
            "${Python3_EXECUTABLE}" "${cc_source}/native_build.py"
            --target "${IDF_TARGET}" --builtin-output "${cc_output}"
        DEPENDS ${cc_inputs} ${cc_extra_inputs} ${cc_headers}
            "${SOLAR_OS_PROJECT_DIR}/scripts/pack_lz4.py"
            "${SOLAR_OS_PROJECT_DIR}/scripts/native_module/layout.ld"
            "${SOLAR_OS_PROJECT_DIR}/scripts/native_riscv_runtime.c"
            "${SOLAR_OS_PROJECT_DIR}/scripts/build_riscv_module_runtime.py"
            "${SOLAR_OS_PROJECT_DIR}/protocol/display_link/include/sdlp_lz4_block.h"
            "${SOLAROS_TINYCC_DIR}/packages/cc/module.toml"
            "${SOLAROS_TINYCC_DIR}/packages/tinycc/module.toml"
            "${SOLAR_OS_PROJECT_DIR}/modules/examples/hello-library/main/hello_library_api.h"
            "${SOLAR_OS_PROJECT_DIR}/src/services/solar_os_native_elf.c"
            "${SOLAR_OS_PROJECT_DIR}/src/services/solar_os_native_elf.h"
        VERBATIM)
    add_custom_target(solar_os_cc_objects DEPENDS "${cc_output}/libsolar_os_cc.a")
    add_dependencies(${target} solar_os_cc_objects)
    target_link_libraries(${target} PUBLIC "${cc_output}/libsolar_os_cc.a")
endfunction()
