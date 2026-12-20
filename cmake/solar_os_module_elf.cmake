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
    idf_build_set_property(COMPILE_OPTIONS
        "-nostartfiles;-nostdlib;-fPIC;-fvisibility=hidden;-Dmain=app_main" APPEND)
    add_custom_command(OUTPUT "${app}"
        BYPRODUCTS "${bundle}" "${unstripped}"
        COMMAND ${CMAKE_C_COMPILER} -nostdlib -r ${lto_flags}
            -Wl,--undefined=app_main ${manifest_flags}
            "$<TARGET_FILE:idf::main>" ${ELF_LIBRARIES} -lgcc -o "${bundle}"
        COMMAND ${CMAKE_OBJCOPY} --remove-section=.eh_frame --remove-section=.eh_frame_hdr
            "${bundle}"
        COMMAND ${CMAKE_C_COMPILER} -nostdlib -fPIC -shared -e app_main
            -Wl,--no-relax -Wl,--gc-sections ${manifest_flags}
            "${bundle}" -o "${unstripped}"
        COMMAND ${CMAKE_STRIP} --strip-unneeded --remove-section=.comment
            --remove-section=.got.loc --remove-section=.dynamic --remove-section=.xt.lit
            --remove-section=.xt.prop --remove-section=.xtensa.info -o "${app}" "${unstripped}"
        DEPENDS idf::main
        VERBATIM)
    add_custom_target(elf ALL DEPENDS "${app}")
    if(ELF_TYPED_APP)
        add_custom_target(typed_elf ALL DEPENDS "${app}")
    endif()
endfunction()
