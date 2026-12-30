include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/solar_os_espdl.cmake")
if(SOLAROS_ESPDL_DIR AND EXISTS "${SOLAROS_ESPDL_DIR}/schema/CMakeLists.txt")
    include("${SOLAROS_ESPDL_DIR}/schema/CMakeLists.txt")
else()
    # Generic inference firmware is independent of the provider checkout.
    idf_component_register()
endif()
