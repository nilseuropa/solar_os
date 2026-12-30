file(GLOB jet_sources "${CMAKE_CURRENT_LIST_DIR}/vendor/*.cpp")
idf_component_register(SRCS ${jet_sources} "engine.cpp" "../library.cpp" "../port.c"
    INCLUDE_DIRS "." "vendor" "${SOLAROS_FIRMWARE_PROJECT_DIR}/include"
        "${SOLAROS_FIRMWARE_PROJECT_DIR}/src/services" "${SOLAROS_FIRMWARE_PROJECT_DIR}/src"
        "${SOLAROS_FIRMWARE_PROJECT_DIR}/scripts")
target_compile_definitions(${COMPONENT_LIB} PRIVATE JET_EXTERNAL_LIBRARY=1)
target_compile_features(${COMPONENT_LIB} PRIVATE cxx_std_17)
