# Link standalone apps that do not use C++ unwinding. Xtensa BFD 2.45
# can corrupt its dynamic relocations when it collects .eh_frame while
# linking a shared app directly from an archive.
function(solar_os_link_module_elf)
    cmake_parse_arguments(ELF "LTO;TYPED_APP" "" "LIBRARIES" ${ARGN})
    set(app "${CMAKE_BINARY_DIR}/${CMAKE_PROJECT_NAME}.app.elf")
    set(unstripped "${CMAKE_BINARY_DIR}/${CMAKE_PROJECT_NAME}.unstripped.elf")
    set(bundle "${CMAKE_BINARY_DIR}/${CMAKE_PROJECT_NAME}.bundle.o")
    set(lto_flags)
    if(ELF_LTO)
        set(lto_flags -flto -O2 -flinker-output=nolto-rel)
    endif()
    set(manifest_flags)
    if(ELF_TYPED_APP)
        set(manifest_flags -Wl,--undefined=solar_os_native_app_manifest)
    endif()
    set(arch_flags)
    set(link_flags)
    set(runtime_objects)
    set(strip_flags --remove-section=.got.loc --remove-section=.xt.lit
        --remove-section=.xt.prop --remove-section=.xtensa.info)
    if(CONFIG_IDF_TARGET_ARCH_RISCV)
        # P4 artifacts must also run on pre-v3 silicon. S31 supports B.
        set(march rv32imafc_zicsr_zifencei)
        if(IDF_TARGET STREQUAL "esp32s31")
            set(march rv32imafcb_zicsr_zifencei)
        endif()
        set(arch_flags "-march=${march}" -mabi=ilp32f -mno-relax)
        set(link_flags -Wl,-Bsymbolic -Wl,-z,max-page-size=4096)
        set(strip_flags --remove-section=.riscv.attributes)
        set(runtime_source "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../scripts/native_riscv_runtime.c")
        set(runtime_object "${CMAKE_BINARY_DIR}/native_riscv_runtime.o")
        add_custom_command(OUTPUT "${runtime_object}"
            COMMAND ${CMAKE_C_COMPILER} ${arch_flags} -Os -fPIC -fvisibility=hidden
                -ffunction-sections -fdata-sections -fno-builtin
                -c "${runtime_source}" -o "${runtime_object}"
            DEPENDS "${runtime_source}" VERBATIM)
        list(APPEND runtime_objects "${runtime_object}")
    endif()
    idf_build_set_property(COMPILE_OPTIONS
        "-nostartfiles;-nostdlib;-fPIC;-fvisibility=hidden;-Dmain=app_main" APPEND)
    if(arch_flags)
        idf_component_get_property(main_lib main COMPONENT_LIB)
        target_compile_options(${main_lib} PRIVATE ${arch_flags})
    endif()
    add_custom_command(OUTPUT "${app}"
        BYPRODUCTS "${bundle}" "${unstripped}"
        COMMAND ${CMAKE_C_COMPILER} ${arch_flags} -nostdlib -r ${lto_flags}
            -Wl,--undefined=app_main ${manifest_flags}
            "$<TARGET_FILE:idf::main>" ${ELF_LIBRARIES} ${runtime_objects} -lgcc -o "${bundle}"
        COMMAND ${CMAKE_OBJCOPY} --remove-section=.eh_frame --remove-section=.eh_frame_hdr
            "${bundle}"
        COMMAND ${CMAKE_C_COMPILER} ${arch_flags} -nostdlib -fPIC -shared -e app_main
            -Wl,--no-relax -Wl,--gc-sections ${link_flags} ${manifest_flags}
            "${bundle}" -o "${unstripped}"
        COMMAND ${CMAKE_STRIP} --strip-unneeded --remove-section=.comment
            --remove-section=.dynamic ${strip_flags} -o "${app}" "${unstripped}"
        DEPENDS idf::main ${runtime_objects}
        VERBATIM)
    add_custom_target(elf ALL DEPENDS "${app}")
    if(ELF_TYPED_APP)
        add_custom_target(typed_elf ALL DEPENDS "${app}")
    endif()
endfunction()
