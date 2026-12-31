file(GLOB aogmaneo_sources "${CMAKE_CURRENT_LIST_DIR}/../vendor/aogmaneo/*.cpp")
idf_component_register(SRCS ${aogmaneo_sources} "../engine.cpp" "../library.cpp" "../port.c"
    INCLUDE_DIRS ".." "${SOLAROS_FIRMWARE_PROJECT_DIR}/include"
        "${SOLAROS_FIRMWARE_PROJECT_DIR}/src/services" "${SOLAROS_FIRMWARE_PROJECT_DIR}/src"
        "${SOLAROS_FIRMWARE_PROJECT_DIR}/scripts")
target_compile_definitions(${COMPONENT_LIB} PRIVATE SOLAR_OS_AOGMANEO_EXTERNAL=1 USE_STD_MATH=1)
target_compile_features(${COMPONENT_LIB} PRIVATE cxx_std_17)
