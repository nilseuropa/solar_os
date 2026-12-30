# Standalone ESP-IDF component with a PIC C++ runtime and private unwind frames.
function(solar_os_link_riscv_cxx_module artifact)
    cmake_parse_arguments(MODULE "MATH_ONLY" "" "" ${ARGN})
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    idf_component_get_property(main_lib main COMPONENT_LIB)
    set(march rv32imafc_zicsr_zifencei)
    if(IDF_TARGET STREQUAL "esp32s31")
        set(march rv32imafcb_zicsr_zifencei)
    endif()
    target_compile_options(${main_lib} PRIVATE "-march=${march}" -mabi=ilp32f -mno-relax
        -O2 -g0 -fPIC -fvisibility=hidden -ffunction-sections -fdata-sections)
    if(NOT MODULE_MATH_ONLY)
        target_compile_options(${main_lib} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:-fexceptions;-frtti>")
    endif()
    set(output "${CMAKE_BINARY_DIR}/${artifact}")
    set(linker "${SOLAROS_FIRMWARE_PROJECT_DIR}/scripts/link_riscv_cxx_module.py")
    set(runtime_args)
    if(MODULE_MATH_ONLY)
        list(APPEND runtime_args --math-only)
    endif()
    add_custom_command(OUTPUT "${output}"
        COMMAND "${Python3_EXECUTABLE}" "${linker}"
            --firmware "${SOLAROS_FIRMWARE_PROJECT_DIR}" --cc "${CMAKE_C_COMPILER}"
            --target "${IDF_TARGET}" --manifest "${CMAKE_CURRENT_SOURCE_DIR}/module.toml"
            --output "${output}" ${runtime_args} "$<TARGET_FILE:idf::main>"
        DEPENDS idf::main "${linker}" "${CMAKE_CURRENT_SOURCE_DIR}/module.toml"
            "${SOLAROS_FIRMWARE_PROJECT_DIR}/scripts/build_riscv_module_runtime.py"
            "${SOLAROS_FIRMWARE_PROJECT_DIR}/scripts/native_riscv_runtime.c"
            "${SOLAROS_FIRMWARE_PROJECT_DIR}/scripts/native_module/riscv_layout.ld"
        VERBATIM)
    add_custom_target(typed_elf ALL DEPENDS "${output}")
    add_custom_target(elf DEPENDS "${output}")
endfunction()
