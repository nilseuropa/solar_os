# Resolve the optional built-in inference provider checkout.
get_filename_component(SOLAROS_ESPDL_FIRMWARE_DIR "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
if(DEFINED ENV{SOLAROS_ESPDL_DIR})
    set(SOLAROS_ESPDL_DIR "$ENV{SOLAROS_ESPDL_DIR}")
else()
    get_filename_component(SOLAROS_ESPDL_DIR "${SOLAROS_ESPDL_FIRMWARE_DIR}/../solaros-espdl" ABSOLUTE)
endif()
