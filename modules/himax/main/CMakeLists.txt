idf_component_register(SRCS "../provider.c" "../manager.c" "../library.c" "../port.c"
    "${SOLAROS_FIRMWARE_PROJECT_DIR}/src/services/solar_os_json_scan.c"
    INCLUDE_DIRS ".." "../compat" "${SOLAROS_FIRMWARE_PROJECT_DIR}/include"
        "${SOLAROS_FIRMWARE_PROJECT_DIR}/src/services")
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -g0 -ffunction-sections -fdata-sections)
