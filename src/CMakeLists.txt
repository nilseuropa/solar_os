get_filename_component(SOLAR_OS_VERSION_FILE
    "${CMAKE_CURRENT_LIST_DIR}/../version.txt"
    ABSOLUTE
)
file(READ "${SOLAR_OS_VERSION_FILE}" SOLAR_OS_VERSION)
string(STRIP "${SOLAR_OS_VERSION}" SOLAR_OS_VERSION)
if(NOT SOLAR_OS_VERSION)
    set(SOLAR_OS_VERSION "0.0.0")
endif()

get_filename_component(SOLAR_OS_PROJECT_DIR "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

get_filename_component(SOLAR_OS_CMAKE_BINARY_DIR "${CMAKE_BINARY_DIR}" ABSOLUTE)
if(SOLAR_OS_CMAKE_BINARY_DIR STREQUAL SOLAR_OS_PROJECT_DIR
        AND DEFINED ENV{PIOENV}
        AND NOT "$ENV{PIOENV}" STREQUAL "")
    set(SOLAR_OS_GENERATED_BASE "${SOLAR_OS_PROJECT_DIR}/.pio/build/$ENV{PIOENV}")
else()
    set(SOLAR_OS_GENERATED_BASE "${SOLAR_OS_CMAKE_BINARY_DIR}")
endif()
set(SOLAR_OS_GENERATED_DIR "${SOLAR_OS_GENERATED_BASE}/generated/solar_os")

if(NOT DEFINED SOLAR_OS_BOARD OR SOLAR_OS_BOARD STREQUAL "")
    if(DEFINED ENV{SOLAR_OS_BOARD} AND NOT "$ENV{SOLAR_OS_BOARD}" STREQUAL "")
        set(SOLAR_OS_BOARD "$ENV{SOLAR_OS_BOARD}")
    elseif(DEFINED ENV{PIOENV} AND NOT "$ENV{PIOENV}" STREQUAL "")
        set(SOLAR_OS_BOARD "$ENV{PIOENV}")
    else()
        set(SOLAR_OS_BOARD "solar_term")
    endif()
endif()

set(SOLAR_OS_BOARD_MANIFEST_DIR "${SOLAR_OS_PROJECT_DIR}/boards/manifests")
set(SOLAR_OS_BOARD_MANIFEST "${SOLAR_OS_BOARD_MANIFEST_DIR}/${SOLAR_OS_BOARD}.toml")
set(SOLAR_OS_BOARD_DRIVER_CATALOG "${SOLAR_OS_PROJECT_DIR}/boards/expansion_drivers.toml")
set(SOLAR_OS_BOARD_GENERATOR "${SOLAR_OS_PROJECT_DIR}/scripts/generate_board_profile.py")
if(EXISTS "${SOLAR_OS_BOARD_MANIFEST}")
    set(SOLAR_OS_BOARD_CONFIG "${SOLAR_OS_GENERATED_DIR}/solar_os_board_config.cmake")
    set(SOLAR_OS_GENERATED_BOARD_HEADER
        "${SOLAR_OS_GENERATED_DIR}/solar_os_board_generated.h")
    file(GLOB SOLAR_OS_BOARD_MANIFEST_INPUTS
        "${SOLAR_OS_BOARD_MANIFEST_DIR}/*.toml"
        "${SOLAR_OS_BOARD_MANIFEST_DIR}/common/*.toml"
    )
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${SOLAR_OS_BOARD_GENERATOR}"
        "${SOLAR_OS_PROJECT_DIR}/scripts/solaros_board_manifest.py"
        "${SOLAR_OS_BOARD_DRIVER_CATALOG}"
        ${SOLAR_OS_BOARD_MANIFEST_INPUTS}
    )
    execute_process(
        COMMAND "${Python3_EXECUTABLE}"
                "${SOLAR_OS_BOARD_GENERATOR}"
                "--manifest" "${SOLAR_OS_BOARD_MANIFEST}"
                "--manifest-dir" "${SOLAR_OS_BOARD_MANIFEST_DIR}"
                "--drivers" "${SOLAR_OS_BOARD_DRIVER_CATALOG}"
                "--cmake" "${SOLAR_OS_BOARD_CONFIG}"
                "--header" "${SOLAR_OS_GENERATED_BOARD_HEADER}"
        RESULT_VARIABLE SOLAR_OS_BOARD_GENERATE_RESULT
    )
    if(NOT SOLAR_OS_BOARD_GENERATE_RESULT EQUAL 0)
        message(FATAL_ERROR "SolarOS board manifest generation failed")
    endif()
else()
    set(SOLAR_OS_BOARD_CONFIG "${SOLAR_OS_PROJECT_DIR}/boards/${SOLAR_OS_BOARD}.cmake")
    if(NOT EXISTS "${SOLAR_OS_BOARD_CONFIG}")
        message(FATAL_ERROR
            "SolarOS board target not found as a manifest or legacy profile: ${SOLAR_OS_BOARD}"
        )
    endif()
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SOLAR_OS_BOARD_CONFIG}")
include("${SOLAR_OS_BOARD_CONFIG}")
if(NOT SOLAR_OS_BOARD_ID OR NOT SOLAR_OS_BOARD_NAME OR NOT SOLAR_OS_BOARD_DEFINE)
    message(FATAL_ERROR "SolarOS board profile is incomplete: ${SOLAR_OS_BOARD_CONFIG}")
endif()
message(STATUS "SolarOS board: ${SOLAR_OS_BOARD_NAME} (${SOLAR_OS_BOARD_ID})")

set(SOLAR_OS_BOARD_CAPABILITY_NAMES
    QEMU
    PSRAM
    DISPLAY
    GFX
    CDC
    USB_HOST
    UART
    SD
    I2C
    SPI
    RTC
    BATTERY
    AUDIO
    AUDIO_INPUT
    WIFI
    BLE
    PS2_KEYBOARD
    GPIO
    ADC
    PWM
    EXPANSION_GPIO
    EXPANSION_I2C
    EXPANSION_SPI
    EXPANSION_UART
    EXPANSION_ADC
    EXPANSION_PWM
    EXPANSION_I2S
    KEY
    BUTTONS
    JOYSTICK
    ADC_DPAD
    STATUS_LED
    DISPLAY_BRIGHTNESS
    TEMPERATURE
    HUMIDITY
    SIMD
    POINTER
    STREAMING_DISPLAY
    CAMERA
)
set(SOLAR_OS_BOARD_CAPABILITY_DEFINES)
set(SOLAR_OS_BOARD_AVAILABLE_CAPABILITIES)
foreach(SOLAR_OS_BOARD_CAPABILITY IN LISTS SOLAR_OS_BOARD_CAPABILITY_NAMES)
    if(NOT DEFINED SOLAR_OS_BOARD_HAS_${SOLAR_OS_BOARD_CAPABILITY})
        set(SOLAR_OS_BOARD_HAS_${SOLAR_OS_BOARD_CAPABILITY} OFF)
    endif()
    if(SOLAR_OS_BOARD_HAS_${SOLAR_OS_BOARD_CAPABILITY})
        list(APPEND SOLAR_OS_BOARD_CAPABILITY_DEFINES
            "SOLAR_OS_BOARD_HAS_${SOLAR_OS_BOARD_CAPABILITY}=1"
        )
        string(TOLOWER "${SOLAR_OS_BOARD_CAPABILITY}" SOLAR_OS_BOARD_CAPABILITY_LOWER)
        list(APPEND SOLAR_OS_BOARD_AVAILABLE_CAPABILITIES
            "${SOLAR_OS_BOARD_CAPABILITY_LOWER}"
        )
    else()
        list(APPEND SOLAR_OS_BOARD_CAPABILITY_DEFINES
            "SOLAR_OS_BOARD_HAS_${SOLAR_OS_BOARD_CAPABILITY}=0"
        )
    endif()
endforeach()
string(REPLACE ";" " " SOLAR_OS_BOARD_AVAILABLE_CAPABILITY_LIST
    "${SOLAR_OS_BOARD_AVAILABLE_CAPABILITIES}"
)

function(solar_os_require_capability capability dependency)
    if(SOLAR_OS_BOARD_HAS_${capability} AND NOT SOLAR_OS_BOARD_HAS_${dependency})
        message(FATAL_ERROR
            "SolarOS board ${SOLAR_OS_BOARD_ID} enables ${capability} without ${dependency}"
        )
    endif()
endfunction()

solar_os_require_capability(DISPLAY GFX)
solar_os_require_capability(DISPLAY_BRIGHTNESS DISPLAY)
solar_os_require_capability(EXPANSION_I2C I2C)
solar_os_require_capability(EXPANSION_SPI SPI)
solar_os_require_capability(EXPANSION_UART UART)
solar_os_require_capability(EXPANSION_I2S GPIO)
solar_os_require_capability(EXPANSION_I2S EXPANSION_GPIO)
solar_os_require_capability(PS2_KEYBOARD GPIO)

if(NOT DEFINED SOLAR_OS_BOARD_PSRAM_BYTES OR
        "${SOLAR_OS_BOARD_PSRAM_BYTES}" STREQUAL "")
    set(SOLAR_OS_BOARD_PSRAM_BYTES 0)
endif()
if(SOLAR_OS_BOARD_HAS_PSRAM AND SOLAR_OS_BOARD_PSRAM_BYTES EQUAL 0)
    message(FATAL_ERROR
        "SolarOS board ${SOLAR_OS_BOARD_ID} enables PSRAM without SOLAR_OS_BOARD_PSRAM_BYTES"
    )
endif()

if(NOT DEFINED SOLAR_OS_FLAVOR OR SOLAR_OS_FLAVOR STREQUAL "")
    if(DEFINED ENV{SOLAR_OS_FLAVOR} AND NOT "$ENV{SOLAR_OS_FLAVOR}" STREQUAL "")
        set(SOLAR_OS_FLAVOR "$ENV{SOLAR_OS_FLAVOR}")
    else()
        set(SOLAR_OS_FLAVOR "full")
    endif()
endif()

if(NOT DEFINED SOLAR_OS_LAYOUT OR SOLAR_OS_LAYOUT STREQUAL "")
    if(DEFINED ENV{SOLAR_OS_LAYOUT} AND NOT "$ENV{SOLAR_OS_LAYOUT}" STREQUAL "")
        set(SOLAR_OS_LAYOUT "$ENV{SOLAR_OS_LAYOUT}")
    else()
        set(SOLAR_OS_LAYOUT "ota")
    endif()
endif()
if(NOT SOLAR_OS_LAYOUT STREQUAL "ota" AND NOT SOLAR_OS_LAYOUT STREQUAL "single")
    message(FATAL_ERROR "Unsupported SolarOS update layout: ${SOLAR_OS_LAYOUT}")
endif()

if(DEFINED SOLAR_OS_FLAVOR_FILE AND NOT SOLAR_OS_FLAVOR_FILE STREQUAL "")
    get_filename_component(SOLAR_OS_FLAVOR_INPUT "${SOLAR_OS_FLAVOR_FILE}" ABSOLUTE)
elseif(DEFINED ENV{SOLAR_OS_FLAVOR_FILE} AND NOT "$ENV{SOLAR_OS_FLAVOR_FILE}" STREQUAL "")
    get_filename_component(SOLAR_OS_FLAVOR_INPUT "$ENV{SOLAR_OS_FLAVOR_FILE}" ABSOLUTE)
else()
    set(SOLAR_OS_FLAVOR_INPUT "${SOLAR_OS_PROJECT_DIR}/flavors/${SOLAR_OS_FLAVOR}.toml")
endif()
if(NOT EXISTS "${SOLAR_OS_FLAVOR_INPUT}")
    message(FATAL_ERROR "SolarOS flavor not found: ${SOLAR_OS_FLAVOR_INPUT}")
endif()
set(SOLAR_OS_PACKAGE_CATALOG "${SOLAR_OS_PROJECT_DIR}/packages/solar_os_packages.toml")
if(NOT EXISTS "${SOLAR_OS_PACKAGE_CATALOG}")
    message(FATAL_ERROR "SolarOS package catalog not found: ${SOLAR_OS_PACKAGE_CATALOG}")
endif()
set(SOLAR_OS_GENERATED_FONT_SENTINEL
    "${SOLAR_OS_PROJECT_DIR}/fonts/build/u8g2/u8g2_font_solar_os_default_r_14_tf.c"
)
if(NOT EXISTS "${SOLAR_OS_GENERATED_FONT_SENTINEL}")
    message(FATAL_ERROR "SolarOS generated default fonts missing: ${SOLAR_OS_GENERATED_FONT_SENTINEL}. Run: make -C fonts/tools/bdfconv && python3 fonts/generate_u8g2_fonts.py")
endif()
if(CMAKE_SCRIPT_MODE_FILE)
    file(GLOB_RECURSE SOLAR_OS_MODULE_MANIFESTS
        "${SOLAR_OS_PROJECT_DIR}/modules/*/module.toml")
else()
    file(GLOB_RECURSE SOLAR_OS_MODULE_MANIFESTS CONFIGURE_DEPENDS
        "${SOLAR_OS_PROJECT_DIR}/modules/*/module.toml")
endif()
if(DEFINED ENV{SOLAROS_TINYCC_DIR})
    set(SOLAROS_TINYCC_DIR "$ENV{SOLAROS_TINYCC_DIR}")
else()
    get_filename_component(SOLAROS_TINYCC_DIR "${SOLAR_OS_PROJECT_DIR}/../solaros-tinycc" ABSOLUTE)
endif()
if(SOLAROS_TINYCC_DIR)
    foreach(cc_module cc tinycc)
        if(EXISTS "${SOLAROS_TINYCC_DIR}/packages/${cc_module}/module.toml")
            list(APPEND SOLAR_OS_MODULE_MANIFESTS "${SOLAROS_TINYCC_DIR}/packages/${cc_module}/module.toml")
        endif()
    endforeach()
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${SOLAR_OS_FLAVOR_INPUT}"
    "${SOLAR_OS_PACKAGE_CATALOG}"
    "${SOLAR_OS_PROJECT_DIR}/scripts/generate_flavor_config.py"
    "${SOLAR_OS_PROJECT_DIR}/scripts/solaros_components.py"
    "${SOLAR_OS_PROJECT_DIR}/scripts/solaros_tinycc.py"
    ${SOLAR_OS_MODULE_MANIFESTS}
    "${SOLAR_OS_GENERATED_FONT_SENTINEL}"
)

file(GLOB SOLAR_OS_BOARD_METADATA_HEADERS
    "${SOLAR_OS_PROJECT_DIR}/include/boards/*.h"
)
file(GLOB SOLAR_OS_BOARD_METADATA_PROFILES
    "${SOLAR_OS_PROJECT_DIR}/boards/*.cmake"
)
set(SOLAR_OS_BOARD_METADATA_VALIDATOR
    "${SOLAR_OS_PROJECT_DIR}/scripts/validate_board_metadata.py"
)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${SOLAR_OS_BOARD_METADATA_VALIDATOR}"
    "${SOLAR_OS_PROJECT_DIR}/include/solar_os_board.h"
    ${SOLAR_OS_BOARD_METADATA_HEADERS}
    ${SOLAR_OS_BOARD_METADATA_PROFILES}
    "${SOLAR_OS_PROJECT_DIR}/src/services/solar_os_board_caps.h"
    "${SOLAR_OS_PROJECT_DIR}/src/services/solar_os_board_caps.c"
    "${SOLAR_OS_PROJECT_DIR}/doc/manual/boards.md"
    "${SOLAR_OS_PROJECT_DIR}/doc/manual/expansion.reference.md"
    "${SOLAR_OS_PROJECT_DIR}/platformio.ini"
)
execute_process(
    COMMAND "${Python3_EXECUTABLE}"
            "${SOLAR_OS_BOARD_METADATA_VALIDATOR}"
            "--root" "${SOLAR_OS_PROJECT_DIR}"
    RESULT_VARIABLE SOLAR_OS_BOARD_METADATA_RESULT
)
if(NOT SOLAR_OS_BOARD_METADATA_RESULT EQUAL 0)
    message(FATAL_ERROR "SolarOS board metadata validation failed")
endif()

set(SOLAR_OS_GENERATED_HEADER "${SOLAR_OS_GENERATED_DIR}/solar_os_config.h")
set(SOLAR_OS_GENERATED_CMAKE "${SOLAR_OS_GENERATED_DIR}/solar_os_config.cmake")
if(NOT DEFINED SOLAR_OS_BOARD_REQUIRED_PACKAGES)
    set(SOLAR_OS_BOARD_REQUIRED_PACKAGES)
endif()
string(REPLACE ";" " " SOLAR_OS_BOARD_REQUIRED_PACKAGE_LIST
    "${SOLAR_OS_BOARD_REQUIRED_PACKAGES}"
)
if(NOT DEFINED SOLAR_OS_FLAVOR_NAME_OVERRIDE)
    set(SOLAR_OS_FLAVOR_NAME_OVERRIDE "")
endif()
execute_process(
    COMMAND "${Python3_EXECUTABLE}"
            "${SOLAR_OS_PROJECT_DIR}/scripts/generate_flavor_config.py"
            "--input" "${SOLAR_OS_FLAVOR_INPUT}"
            "--name-override" "${SOLAR_OS_FLAVOR_NAME_OVERRIDE}"
            "--packages" "${SOLAR_OS_PACKAGE_CATALOG}"
            "--board-capabilities" "${SOLAR_OS_BOARD_AVAILABLE_CAPABILITY_LIST}"
            "--board-required-packages" "${SOLAR_OS_BOARD_REQUIRED_PACKAGE_LIST}"
            "--layout" "${SOLAR_OS_LAYOUT}"
            "--target" "${IDF_TARGET}"
            "--header" "${SOLAR_OS_GENERATED_HEADER}"
            "--cmake" "${SOLAR_OS_GENERATED_CMAKE}"
    RESULT_VARIABLE SOLAR_OS_FLAVOR_GENERATE_RESULT
)
if(NOT SOLAR_OS_FLAVOR_GENERATE_RESULT EQUAL 0)
    message(FATAL_ERROR "SolarOS flavor generation failed")
endif()
include("${SOLAR_OS_GENERATED_CMAKE}")

set(SOLAR_OS_EXPANSION_PROFILE_GENERATOR "${SOLAR_OS_PROJECT_DIR}/scripts/generate_expansion_profiles.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${SOLAR_OS_EXPANSION_PROFILE_GENERATOR}" "${SOLAR_OS_BOARD_DRIVER_CATALOG}")
execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${SOLAR_OS_EXPANSION_PROFILE_GENERATOR}"
            "--catalog" "${SOLAR_OS_BOARD_DRIVER_CATALOG}"
            "--packages" "${SOLAR_OS_PACKAGE_ID_LIST}"
            "--output" "${SOLAR_OS_GENERATED_DIR}/solar_os_expansion_profiles_generated.h"
    RESULT_VARIABLE SOLAR_OS_EXPANSION_PROFILE_RESULT
)
if(NOT SOLAR_OS_EXPANSION_PROFILE_RESULT EQUAL 0)
    message(FATAL_ERROR "SolarOS expansion profile generation failed")
endif()

# Compile profile defaults from the same descriptions used by the desktop CLI.
# Empty options produce standard maps and remove overrides from previous builds.
foreach(SOLAR_OS_KEYMAP_OPTION SOLAR_OS_KEYMAP_PROFILE SOLAR_OS_KEYMAP_FILE SOLAR_OS_KEYMAPS_FILE)
    if(NOT DEFINED ${SOLAR_OS_KEYMAP_OPTION})
        set(${SOLAR_OS_KEYMAP_OPTION} "$ENV{${SOLAR_OS_KEYMAP_OPTION}}")
    endif()
endforeach()
set(SOLAR_OS_KEYMAP_GENERATOR "${SOLAR_OS_PROJECT_DIR}/scripts/generate_keymaps.py")
file(GLOB SOLAR_OS_KEYMAP_PROFILES "${SOLAR_OS_PROJECT_DIR}/keymaps/profiles/*.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${SOLAR_OS_KEYMAP_GENERATOR}"
    "${SOLAR_OS_PROJECT_DIR}/scripts/solaros_keymap.py"
    "${SOLAR_OS_PROJECT_DIR}/scripts/solaros_keymap_build.py"
    ${SOLAR_OS_KEYMAP_PROFILES}
)
execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${SOLAR_OS_KEYMAP_GENERATOR}"
        "--root" "${SOLAR_OS_PROJECT_DIR}" "--output-dir" "${SOLAR_OS_GENERATED_DIR}"
        "--profile" "${SOLAR_OS_KEYMAP_PROFILE}" "--file" "${SOLAR_OS_KEYMAP_FILE}"
        "--index" "${SOLAR_OS_KEYMAPS_FILE}"
        "--dependencies" "${SOLAR_OS_GENERATED_DIR}/solar_os_keymap_inputs.cmake"
    RESULT_VARIABLE SOLAR_OS_KEYMAP_GENERATE_RESULT
)
if(NOT SOLAR_OS_KEYMAP_GENERATE_RESULT EQUAL 0)
    message(FATAL_ERROR "SolarOS keymap generation failed")
endif()
include("${SOLAR_OS_GENERATED_DIR}/solar_os_keymap_inputs.cmake")

# Language layouts (keymaps/layouts/*.json, generated from xkeyboard-config).
set(SOLAR_OS_KEYBOARD_LAYOUT_COMPILER "${SOLAR_OS_PROJECT_DIR}/scripts/compile_keyboard_layouts.py")
file(GLOB SOLAR_OS_KEYBOARD_LAYOUT_FILES "${SOLAR_OS_PROJECT_DIR}/keymaps/layouts/*.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${SOLAR_OS_KEYBOARD_LAYOUT_COMPILER}"
    "${SOLAR_OS_PROJECT_DIR}/scripts/generate_keyboard_layouts.py"
    ${SOLAR_OS_KEYBOARD_LAYOUT_FILES}
)
execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${SOLAR_OS_KEYBOARD_LAYOUT_COMPILER}"
        "--output" "${SOLAR_OS_GENERATED_DIR}/solar_os_keyboard_layouts_generated.h"
    RESULT_VARIABLE SOLAR_OS_KEYBOARD_LAYOUT_RESULT
)
if(NOT SOLAR_OS_KEYBOARD_LAYOUT_RESULT EQUAL 0)
    message(FATAL_ERROR "SolarOS keyboard layout generation failed")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${SOLAR_OS_KEYMAP_INPUTS})
foreach(SOLAR_OS_KEYMAP_PACKAGE IN LISTS SOLAR_OS_KEYMAP_REQUIRED_PACKAGES)
    if(NOT SOLAR_OS_PACKAGE_${SOLAR_OS_KEYMAP_PACKAGE})
        message(FATAL_ERROR "Custom keymap requires package ${SOLAR_OS_KEYMAP_PACKAGE} in the selected flavor")
    endif()
endforeach()
if(SOLAR_OS_PACKAGE_EXPANSION_GPIO_MATRIX)
    set(SOLAR_OS_KEYBOARD_PATCH "${SOLAR_OS_PROJECT_DIR}/scripts/patch_keyboard_button.py")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SOLAR_OS_KEYBOARD_PATCH}")
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${SOLAR_OS_KEYBOARD_PATCH}"
        "${SOLAR_OS_PROJECT_DIR}/managed_components/espressif__keyboard_button"
        RESULT_VARIABLE SOLAR_OS_KEYBOARD_PATCH_RESULT)
    if(NOT SOLAR_OS_KEYBOARD_PATCH_RESULT EQUAL 0)
        message(FATAL_ERROR "SolarOS keyboard scanner overlay failed")
    endif()
endif()

if(SOLAR_OS_PACKAGE_SERVICE_NATIVE_MODULES)
    set(SOLAR_OS_NATIVE_ELF_PATCH "${SOLAR_OS_PROJECT_DIR}/scripts/patch_native_elf.py")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SOLAR_OS_NATIVE_ELF_PATCH}")
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${SOLAR_OS_NATIVE_ELF_PATCH}"
        "${SOLAR_OS_PROJECT_DIR}/managed_components/espressif__elf_loader"
        RESULT_VARIABLE SOLAR_OS_NATIVE_ELF_PATCH_RESULT)
    if(NOT SOLAR_OS_NATIVE_ELF_PATCH_RESULT EQUAL 0)
        message(FATAL_ERROR "SolarOS native ELF overlay failed")
    endif()
endif()

if(SOLAR_OS_PACKAGE_BACKEND_INFERENCE_ESPDL)
    include("${SOLAR_OS_PROJECT_DIR}/cmake/solar_os_espdl.cmake")
    if(NOT SOLAROS_ESPDL_DIR OR NOT EXISTS "${SOLAROS_ESPDL_DIR}/src/solar_os_inference_espdl.cpp")
        message(FATAL_ERROR "The inference_backend group requires the solaros-espdl checkout; set SOLAROS_ESPDL_DIR")
    endif()
    set(SOLAR_OS_ESPDL_DIR "${SOLAR_OS_PROJECT_DIR}/managed_components/espressif__esp-dl")
    set(SOLAR_OS_ESPDL_PATCH "${SOLAROS_ESPDL_DIR}/scripts/patch_espdl.py")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${SOLAR_OS_PROJECT_DIR}/cmake/solar_os_espdl.cmake"
        "${SOLAR_OS_ESPDL_PATCH}" "${SOLAROS_ESPDL_DIR}/scripts/espdl/worker_runtime.inc")
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${SOLAR_OS_ESPDL_PATCH}"
        "${SOLAR_OS_ESPDL_DIR}" RESULT_VARIABLE SOLAR_OS_ESPDL_PATCH_RESULT)
    if(NOT SOLAR_OS_ESPDL_PATCH_RESULT EQUAL 0)
        message(FATAL_ERROR "SolarOS ESP-DL ownership/allocation overlay failed")
    endif()
endif()
message(STATUS "SolarOS flavor: ${SOLAR_OS_FLAVOR_NAME} (${SOLAR_OS_FLAVOR_INPUT})")
message(STATUS "SolarOS update layout: ${SOLAR_OS_LAYOUT}")

set(SOLAR_OS_MANUAL_INPUT "${SOLAR_OS_PROJECT_DIR}/doc/manual")
set(SOLAR_OS_MANUAL_GENERATOR "${SOLAR_OS_PROJECT_DIR}/scripts/generate_manual.py")
file(GLOB SOLAR_OS_MANUAL_SOURCES
    "${SOLAR_OS_MANUAL_INPUT}/*.md"
)
set(SOLAR_OS_GENERATED_MANUAL_HEADER
    "${SOLAR_OS_GENERATED_DIR}/solar_os_manual_data.h"
)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    ${SOLAR_OS_MANUAL_SOURCES}
    "${SOLAR_OS_MANUAL_GENERATOR}"
)
execute_process(
    COMMAND "${Python3_EXECUTABLE}"
            "${SOLAR_OS_MANUAL_GENERATOR}"
            "--input" "${SOLAR_OS_MANUAL_INPUT}"
            "--packages" "${SOLAR_OS_PACKAGE_CATALOG}"
            "--output" "${SOLAR_OS_GENERATED_MANUAL_HEADER}"
    RESULT_VARIABLE SOLAR_OS_MANUAL_GENERATE_RESULT
)
if(NOT SOLAR_OS_MANUAL_GENERATE_RESULT EQUAL 0)
    message(FATAL_ERROR "SolarOS manual generation failed")
endif()

if((SOLAR_OS_PACKAGE_EXPANSION_PCD8544 OR
        SOLAR_OS_PACKAGE_EXPANSION_IT8951 OR
        SOLAR_OS_PACKAGE_EXPANSION_SSD1677 OR
        SOLAR_OS_PACKAGE_EXPANSION_SSD1683 OR
        SOLAR_OS_PACKAGE_EXPANSION_SSD1306)
        AND NOT SOLAR_OS_BOARD_HAS_GFX)
    message(FATAL_ERROR
        "SolarOS board ${SOLAR_OS_BOARD_ID} enables an expansion display package without GFX"
    )
endif()

if(SOLAR_OS_PACKAGE_REQUIRED_CAPABILITIES)
    string(REPLACE " " ";" SOLAR_OS_REQUIRED_CAPABILITY_LIST
        "${SOLAR_OS_PACKAGE_REQUIRED_CAPABILITIES}"
    )
    foreach(SOLAR_OS_REQUIRED_CAPABILITY IN LISTS SOLAR_OS_REQUIRED_CAPABILITY_LIST)
        if(SOLAR_OS_REQUIRED_CAPABILITY STREQUAL "")
            continue()
        endif()
        string(TOUPPER "${SOLAR_OS_REQUIRED_CAPABILITY}" SOLAR_OS_REQUIRED_CAPABILITY_UPPER)
        if(NOT SOLAR_OS_REQUIRED_CAPABILITY_UPPER IN_LIST SOLAR_OS_BOARD_CAPABILITY_NAMES)
            message(FATAL_ERROR
                "SolarOS package catalog references unknown board capability: ${SOLAR_OS_REQUIRED_CAPABILITY}"
            )
        endif()
        if(NOT SOLAR_OS_BOARD_HAS_${SOLAR_OS_REQUIRED_CAPABILITY_UPPER})
            message(FATAL_ERROR
                "SolarOS flavor ${SOLAR_OS_FLAVOR_NAME} requires board capability "
                "${SOLAR_OS_REQUIRED_CAPABILITY}, but board ${SOLAR_OS_BOARD_ID} does not provide it"
            )
        endif()
    endforeach()
endif()

if(NOT DEFINED SOLAR_OS_OTA_PUBLIC_KEY_FILE OR
        "${SOLAR_OS_OTA_PUBLIC_KEY_FILE}" STREQUAL "")
    if(DEFINED ENV{SOLAR_OS_OTA_PUBLIC_KEY_FILE} AND
            NOT "$ENV{SOLAR_OS_OTA_PUBLIC_KEY_FILE}" STREQUAL "")
        set(SOLAR_OS_OTA_PUBLIC_KEY_FILE "$ENV{SOLAR_OS_OTA_PUBLIC_KEY_FILE}")
    else()
        set(SOLAR_OS_OTA_PUBLIC_KEY_FILE "${SOLAR_OS_PROJECT_DIR}/keys/ota_signing_public.pem")
    endif()
endif()
if(NOT EXISTS "${SOLAR_OS_OTA_PUBLIC_KEY_FILE}")
    message(FATAL_ERROR "SolarOS OTA public key not found: ${SOLAR_OS_OTA_PUBLIC_KEY_FILE}")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${SOLAR_OS_OTA_PUBLIC_KEY_FILE}"
)
file(READ "${SOLAR_OS_OTA_PUBLIC_KEY_FILE}" SOLAR_OS_OTA_PUBLIC_KEY_PEM)
string(REPLACE "\\" "\\\\" SOLAR_OS_OTA_PUBLIC_KEY_ESC "${SOLAR_OS_OTA_PUBLIC_KEY_PEM}")
string(REPLACE "\"" "\\\"" SOLAR_OS_OTA_PUBLIC_KEY_ESC "${SOLAR_OS_OTA_PUBLIC_KEY_ESC}")
string(REPLACE "\n" "\\n" SOLAR_OS_OTA_PUBLIC_KEY_ESC "${SOLAR_OS_OTA_PUBLIC_KEY_ESC}")
set(SOLAR_OS_GENERATED_OTA_KEY_HEADER "${SOLAR_OS_GENERATED_DIR}/solar_os_ota_key.h")
file(WRITE "${SOLAR_OS_GENERATED_OTA_KEY_HEADER}"
    "/* Generated by CMake. Do not edit. */\n"
    "#pragma once\n\n"
    "#define SOLAR_OS_OTA_PUBLIC_KEY_PEM \"${SOLAR_OS_OTA_PUBLIC_KEY_ESC}\"\n"
    "#define SOLAR_OS_OTA_PUBLIC_KEY_FILE \"${SOLAR_OS_OTA_PUBLIC_KEY_FILE}\"\n"
)

set(SOLAR_OS_SRCS)
set(SOLAR_OS_REQUIRES)

function(solar_os_require_board_driver is_enabled capability_name variable_name)
    if(${is_enabled} AND
            (NOT DEFINED ${variable_name} OR "${${variable_name}}" STREQUAL ""))
        message(FATAL_ERROR
            "SolarOS board ${SOLAR_OS_BOARD_ID} enables ${capability_name} without ${variable_name}"
        )
    endif()
endfunction()

set(SOLAR_OS_BOARD_NEEDS_I2C OFF)
if(NOT DEFINED SOLAR_OS_BOARD_AUDIO_NEEDS_I2C)
    set(SOLAR_OS_BOARD_AUDIO_NEEDS_I2C OFF)
endif()
if(NOT DEFINED SOLAR_OS_BOARD_POINTER_NEEDS_I2C)
    set(SOLAR_OS_BOARD_POINTER_NEEDS_I2C OFF)
endif()
if(SOLAR_OS_BOARD_HAS_I2C OR
        SOLAR_OS_BOARD_HAS_RTC OR
        SOLAR_OS_BOARD_HAS_TEMPERATURE OR
        SOLAR_OS_BOARD_HAS_HUMIDITY OR
        SOLAR_OS_BOARD_AUDIO_NEEDS_I2C OR
        SOLAR_OS_BOARD_POINTER_NEEDS_I2C)
    set(SOLAR_OS_BOARD_NEEDS_I2C ON)
endif()
set(SOLAR_OS_BOARD_HAS_SENSORS OFF)
if(SOLAR_OS_BOARD_HAS_TEMPERATURE OR SOLAR_OS_BOARD_HAS_HUMIDITY)
    set(SOLAR_OS_BOARD_HAS_SENSORS ON)
endif()
solar_os_require_board_driver("${SOLAR_OS_BOARD_HAS_CDC}" CDC SOLAR_OS_BOARD_CDC_DRIVER)
if(SOLAR_OS_BOARD_HAS_USB_HOST AND
        (NOT IDF_TARGET STREQUAL "esp32s3" OR
         (SOLAR_OS_BOARD_HAS_CDC AND
          NOT SOLAR_OS_BOARD_CDC_DRIVER STREQUAL "usb_serial_jtag")))
    message(FATAL_ERROR "USB_HOST requires ESP32-S3 and, when CDC is enabled, the USB Serial/JTAG CDC driver")
endif()
solar_os_require_board_driver("${SOLAR_OS_BOARD_HAS_DISPLAY}" DISPLAY SOLAR_OS_BOARD_DISPLAY_DRIVER)
solar_os_require_board_driver("${SOLAR_OS_BOARD_HAS_UART}" UART SOLAR_OS_BOARD_UART_DRIVER)
solar_os_require_board_driver("${SOLAR_OS_BOARD_HAS_SD}" SD SOLAR_OS_BOARD_STORAGE_DRIVER)
solar_os_require_board_driver("${SOLAR_OS_BOARD_NEEDS_I2C}" I2C SOLAR_OS_BOARD_I2C_DRIVER)
solar_os_require_board_driver("${SOLAR_OS_BOARD_HAS_SPI}" SPI SOLAR_OS_BOARD_SPI_DRIVER)
solar_os_require_board_driver("${SOLAR_OS_BOARD_HAS_RTC}" RTC SOLAR_OS_BOARD_RTC_DRIVER)
solar_os_require_board_driver("${SOLAR_OS_BOARD_HAS_SENSORS}" SENSORS SOLAR_OS_BOARD_SENSOR_DRIVER)
solar_os_require_board_driver("${SOLAR_OS_BOARD_HAS_AUDIO}" AUDIO SOLAR_OS_BOARD_AUDIO_DRIVER)
solar_os_require_board_driver("${SOLAR_OS_BOARD_HAS_GPIO}" GPIO SOLAR_OS_BOARD_GPIO_DRIVER)
solar_os_require_board_driver("${SOLAR_OS_BOARD_HAS_ADC}" ADC SOLAR_OS_BOARD_ADC_DRIVER)
solar_os_require_board_driver("${SOLAR_OS_BOARD_HAS_BATTERY}" BATTERY SOLAR_OS_BOARD_BATTERY_DRIVER)
solar_os_require_board_driver("${SOLAR_OS_BOARD_HAS_PWM}" PWM SOLAR_OS_BOARD_PWM_DRIVER)
solar_os_require_board_driver("${SOLAR_OS_BOARD_HAS_POINTER}" POINTER SOLAR_OS_BOARD_POINTER_DRIVER)

if(NOT DEFINED SOLAR_OS_BOARD_SRCS)
    set(SOLAR_OS_BOARD_SRCS)
endif()
if(NOT DEFINED SOLAR_OS_BOARD_REQUIRES)
    set(SOLAR_OS_BOARD_REQUIRES)
endif()
set(SOLAR_OS_BOARD_STORAGE_DEFINES
    SOLAR_OS_BOARD_STORAGE_SDMMC=0
    SOLAR_OS_BOARD_STORAGE_SDSPI=0
)
if(DEFINED SOLAR_OS_BOARD_STORAGE_DRIVER)
    if(SOLAR_OS_BOARD_STORAGE_DRIVER STREQUAL "sdmmc")
        set(SOLAR_OS_BOARD_STORAGE_DEFINES
            SOLAR_OS_BOARD_STORAGE_SDMMC=1
            SOLAR_OS_BOARD_STORAGE_SDSPI=0
        )
    elseif(SOLAR_OS_BOARD_STORAGE_DRIVER STREQUAL "sdspi")
        set(SOLAR_OS_BOARD_STORAGE_DEFINES
            SOLAR_OS_BOARD_STORAGE_SDMMC=0
            SOLAR_OS_BOARD_STORAGE_SDSPI=1
        )
    endif()
endif()
list(APPEND SOLAR_OS_SRCS ${SOLAR_OS_BOARD_SRCS})
if(NOT SOLAR_OS_BOARD_CDC_DRIVER STREQUAL "tinyusb_composite")
    list(APPEND SOLAR_OS_SRCS "drivers/hid_port_unavailable.c")
endif()
list(APPEND SOLAR_OS_REQUIRES ${SOLAR_OS_BOARD_REQUIRES})

list(APPEND SOLAR_OS_SRCS ${SOLAR_OS_PACKAGE_SRCS})
if(SOLAR_OS_PACKAGE_BACKEND_INFERENCE_ESPDL)
    list(APPEND SOLAR_OS_SRCS
        "${SOLAROS_ESPDL_DIR}/src/solar_os_inference_espdl.cpp"
        "${SOLAROS_ESPDL_DIR}/src/solar_os_inference_espdl_api.cpp")
endif()
list(APPEND SOLAR_OS_REQUIRES ${SOLAR_OS_PACKAGE_REQUIRES})
if(IDF_TARGET STREQUAL "esp32s31")
    list(APPEND SOLAR_OS_REQUIRES esp_driver_i2s)
    # The DSP service uses its portable implementation on the S31.
    list(REMOVE_ITEM SOLAR_OS_REQUIRES espressif__esp-dsp)
endif()
if(IDF_VERSION_MAJOR GREATER_EQUAL 6)
    list(APPEND SOLAR_OS_REQUIRES esp_hal_i2s solaros_ssh2)
    if("json" IN_LIST SOLAR_OS_REQUIRES)
        list(REMOVE_ITEM SOLAR_OS_REQUIRES json)
        list(APPEND SOLAR_OS_REQUIRES espressif__cjson)
    endif()
    if("mqtt" IN_LIST SOLAR_OS_REQUIRES)
        list(REMOVE_ITEM SOLAR_OS_REQUIRES mqtt)
        list(APPEND SOLAR_OS_REQUIRES espressif__mqtt)
    endif()
endif()
list(REMOVE_DUPLICATES SOLAR_OS_SRCS)
list(REMOVE_DUPLICATES SOLAR_OS_REQUIRES)
set_property(GLOBAL PROPERTY SOLAR_OS_LWIP_ROUTING "${SOLAR_OS_PACKAGE_SERVICE_NETWORK}")

set(SOLAR_OS_FLAVOR_STAMP
    "${SOLAR_OS_FLAVOR_NAME}:${SOLAR_OS_PACKAGE_LIST}"
)

set(SOLAR_OS_EXTRA_INCLUDE_DIRS)
if(SOLAR_OS_PACKAGE_BACKEND_INFERENCE_ESPDL)
    list(APPEND SOLAR_OS_EXTRA_INCLUDE_DIRS "${SOLAROS_ESPDL_DIR}/src")
endif()
if(SOLAR_OS_PACKAGE_SERVICE_DISPLAY_LINK)
    list(APPEND SOLAR_OS_EXTRA_INCLUDE_DIRS "../protocol/display_link/include")
endif()
if(SOLAR_OS_PACKAGE_SERVICE_SC2)
    # SC2 core headers; Ed25519 field/group code is shared with MeshCore.
    list(APPEND SOLAR_OS_EXTRA_INCLUDE_DIRS
        "../protocol/sc2/include"
        "../src/vendor/ed25519"
    )
endif()

if(SOLAR_OS_PACKAGE_EXPANSION_E0470A10)
    list(APPEND SOLAR_OS_EXTRA_INCLUDE_DIRS "vendor/e0470a10/panel" "vendor/e0470a10/pmic")
    set_property(GLOBAL PROPERTY SOLAR_OS_E0470A10 ON)
endif()

if(SOLAR_OS_PACKAGE_BHI260AP)
    list(APPEND SOLAR_OS_EXTRA_INCLUDE_DIRS "vendor/bhy2")
endif()

# The version is a component-wide compile definition. Make it an explicit
# object dependency so incremental builds cannot link stale version strings
# after version.txt changes.
set_property(SOURCE ${SOLAR_OS_SRCS} APPEND PROPERTY OBJECT_DEPENDS
    "${SOLAR_OS_VERSION_FILE}"
)

set(SOLAR_OS_LINKER_FRAGMENTS)
if(SOLAR_OS_PACKAGE_APP_CC)
    list(APPEND SOLAR_OS_LINKER_FRAGMENTS "cc_memory.lf")
endif()
if(SOLAR_OS_PACKAGE_DRIVER_CAMERA_ESP32)
    list(APPEND SOLAR_OS_LINKER_FRAGMENTS "camera_memory.lf")
endif()

idf_component_register(
    SRCS ${SOLAR_OS_SRCS}
    INCLUDE_DIRS "." "apps" "board" "drivers" "jobs" "services" "shell"
                 "../include" "${SOLAR_OS_GENERATED_DIR}"
                 ${SOLAR_OS_EXTRA_INCLUDE_DIRS}
    REQUIRES ${SOLAR_OS_REQUIRES}
    LDFRAGMENTS ${SOLAR_OS_LINKER_FRAGMENTS}
)

if(SOLAR_OS_PACKAGE_EXPANSION_E0470A10)
    target_add_binary_data(${COMPONENT_LIB} "vendor/e0470a10/panel/E0470_epdw.bin" BINARY)
    target_link_options(${COMPONENT_LIB} INTERFACE "LINKER:--wrap=gdma_start")
endif()

if(IDF_VERSION_MAJOR GREATER_EQUAL 6)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE SOLAR_OS_SDK_PSA_CRYPTO=1)
endif()

if(IDF_VERSION_MAJOR GREATER_EQUAL 6 AND IDF_TARGET STREQUAL "esp32s31")
    # Optional completion tables and bounded formatting in the shell trigger
    # additional GCC diagnostics when building a small firmware flavor.
    set_property(SOURCE apps/solar_os_shell.c shell/solar_os_shell_hardware.c
        APPEND PROPERTY COMPILE_OPTIONS -Wno-error=unused-const-variable)
    set_property(SOURCE apps/solar_os_shell.c APPEND PROPERTY COMPILE_OPTIONS
        -Wno-error=format-truncation)
endif()

if(SOLAR_OS_PACKAGE_APP_CC)
    include("${SOLAR_OS_PROJECT_DIR}/cmake/solar_os_cc_builtin.cmake")
    solar_os_link_builtin_cc(${COMPONENT_LIB})
endif()

include("${SOLAR_OS_PROJECT_DIR}/cmake/solar_os_components.cmake")
solar_os_link_components(${COMPONENT_LIB})

if(SOLAR_OS_PACKAGE_JOB_DISPLAYD)
    set(SOLAR_OS_DISPLAY_PAGE_INPUT "${CMAKE_CURRENT_LIST_DIR}/jobs/displayd_page_html.inc")
    set(SOLAR_OS_DISPLAY_PAGE_PACK "${SOLAR_OS_PROJECT_DIR}/scripts/pack_display_page.py")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${SOLAR_OS_DISPLAY_PAGE_INPUT}" "${SOLAR_OS_DISPLAY_PAGE_PACK}")
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${SOLAR_OS_DISPLAY_PAGE_PACK}"
        "${SOLAR_OS_DISPLAY_PAGE_INPUT}" "${SOLAR_OS_GENERATED_DIR}/solar_os_display_page_packed.h"
        RESULT_VARIABLE SOLAR_OS_DISPLAY_PAGE_RESULT)
    if(NOT SOLAR_OS_DISPLAY_PAGE_RESULT EQUAL 0)
        message(FATAL_ERROR "SolarOS display page packing failed")
    endif()
endif()

if(SOLAR_OS_PACKAGE_APP_FLASH)
    idf_component_get_property(SOLAR_OS_FLASHER_DIR espressif__esp-serial-flasher COMPONENT_DIR)
    idf_component_get_property(SOLAR_OS_FLASHER_LIB espressif__esp-serial-flasher COMPONENT_LIB)
    set(SOLAR_OS_FLASHER_PACK "${SOLAR_OS_PROJECT_DIR}/scripts/pack_flash_stubs.py")
    set(SOLAR_OS_FLASHER_GENERATED "${SOLAR_OS_GENERATED_DIR}/flash_stubs")
    file(GLOB SOLAR_OS_FLASHER_STUBS CONFIGURE_DEPENDS "${SOLAR_OS_FLASHER_DIR}/src/stubs/esp_stub_*.c")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${SOLAR_OS_FLASHER_PACK}" ${SOLAR_OS_FLASHER_STUBS}
        "${SOLAR_OS_FLASHER_DIR}/src/esp_loader.c" "${SOLAR_OS_FLASHER_DIR}/src/protocol_sdio.c")
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${SOLAR_OS_FLASHER_PACK}"
        "${SOLAR_OS_FLASHER_DIR}" "${SOLAR_OS_FLASHER_GENERATED}"
        RESULT_VARIABLE SOLAR_OS_FLASHER_PACK_RESULT)
    if(NOT SOLAR_OS_FLASHER_PACK_RESULT EQUAL 0)
        message(FATAL_ERROR "SolarOS serial flasher stub packing failed")
    endif()
    get_target_property(SOLAR_OS_FLASHER_SOURCES ${SOLAR_OS_FLASHER_LIB} SOURCES)
    set(SOLAR_OS_FLASHER_PACKED_SOURCES)
    foreach(SOLAR_OS_FLASHER_SOURCE IN LISTS SOLAR_OS_FLASHER_SOURCES)
        get_filename_component(SOLAR_OS_FLASHER_NAME "${SOLAR_OS_FLASHER_SOURCE}" NAME)
        if(SOLAR_OS_FLASHER_NAME MATCHES "^(esp_loader|protocol_sdio|esp_stub_.*)\\.c$")
            list(APPEND SOLAR_OS_FLASHER_PACKED_SOURCES "${SOLAR_OS_FLASHER_GENERATED}/${SOLAR_OS_FLASHER_NAME}")
        elseif(IS_ABSOLUTE "${SOLAR_OS_FLASHER_SOURCE}")
            list(APPEND SOLAR_OS_FLASHER_PACKED_SOURCES "${SOLAR_OS_FLASHER_SOURCE}")
        else()
            list(APPEND SOLAR_OS_FLASHER_PACKED_SOURCES "${SOLAR_OS_FLASHER_DIR}/${SOLAR_OS_FLASHER_SOURCE}")
        endif()
    endforeach()
    set_property(TARGET ${SOLAR_OS_FLASHER_LIB} PROPERTY SOURCES ${SOLAR_OS_FLASHER_PACKED_SOURCES})
    target_include_directories(${SOLAR_OS_FLASHER_LIB} PRIVATE "${SOLAR_OS_PROJECT_DIR}/src/apps")
endif()

if(SOLAR_OS_PACKAGE_SERVICE_USB_HOST)
    # Keep the pinned managed component pristine. Compile a generated copy
    # with lifecycle mutex cleanup and transfer-error checks.
    idf_component_get_property(SOLAR_OS_USB_HID_DIR espressif__usb_host_hid COMPONENT_DIR)
    idf_component_get_property(SOLAR_OS_USB_HID_LIB espressif__usb_host_hid COMPONENT_LIB)
    set(SOLAR_OS_USB_HID_PATCH "${SOLAR_OS_PROJECT_DIR}/scripts/patch_usb_hid.py")
    set(SOLAR_OS_USB_HID_SOURCE "${SOLAR_OS_USB_HID_DIR}/hid_host.c")
    set(SOLAR_OS_USB_HID_GENERATED "${SOLAR_OS_GENERATED_DIR}/hid_host.c")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${SOLAR_OS_USB_HID_PATCH}" "${SOLAR_OS_USB_HID_SOURCE}")
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${SOLAR_OS_USB_HID_PATCH}"
        "${SOLAR_OS_USB_HID_SOURCE}" "${SOLAR_OS_USB_HID_GENERATED}"
        RESULT_VARIABLE SOLAR_OS_USB_HID_PATCH_RESULT)
    if(NOT SOLAR_OS_USB_HID_PATCH_RESULT EQUAL 0)
        message(FATAL_ERROR "SolarOS USB HID patch failed")
    endif()
    set_property(TARGET ${SOLAR_OS_USB_HID_LIB} PROPERTY SOURCES "${SOLAR_OS_USB_HID_GENERATED}")
endif()

if(SOLAR_OS_PACKAGE_SERVICE_USB_SERIAL)
    foreach(SOLAR_OS_VCP_KIND IN ITEMS ch34x cp210x)
        set(SOLAR_OS_VCP_COMPONENT "espressif__usb_host_${SOLAR_OS_VCP_KIND}_vcp")
        idf_component_get_property(SOLAR_OS_VCP_DIR ${SOLAR_OS_VCP_COMPONENT} COMPONENT_DIR)
        idf_component_get_property(SOLAR_OS_VCP_LIB ${SOLAR_OS_VCP_COMPONENT} COMPONENT_LIB)
        set(SOLAR_OS_VCP_SOURCE "${SOLAR_OS_VCP_DIR}/usb_host_${SOLAR_OS_VCP_KIND}_vcp.c")
        set(SOLAR_OS_VCP_GENERATED "${SOLAR_OS_GENERATED_DIR}/usb_host_${SOLAR_OS_VCP_KIND}_vcp.c")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
            "${SOLAR_OS_PROJECT_DIR}/scripts/patch_usb_vcp.py" "${SOLAR_OS_VCP_SOURCE}")
        execute_process(COMMAND "${Python3_EXECUTABLE}" "${SOLAR_OS_PROJECT_DIR}/scripts/patch_usb_vcp.py"
            "${SOLAR_OS_VCP_KIND}" "${SOLAR_OS_VCP_SOURCE}" "${SOLAR_OS_VCP_GENERATED}"
            RESULT_VARIABLE SOLAR_OS_VCP_RESULT)
        if(NOT SOLAR_OS_VCP_RESULT EQUAL 0)
            message(FATAL_ERROR "SolarOS USB VCP patch failed")
        endif()
        set_property(TARGET ${SOLAR_OS_VCP_LIB} PROPERTY SOURCES "${SOLAR_OS_VCP_GENERATED}")
    endforeach()
endif()

if(SOLAR_OS_PACKAGE_SERVICE_USB_STORAGE)
    idf_component_get_property(SOLAR_OS_USB_MSC_DIR espressif__usb_host_msc COMPONENT_DIR)
    idf_component_get_property(SOLAR_OS_USB_MSC_LIB espressif__usb_host_msc COMPONENT_LIB)
    set(SOLAR_OS_USB_MSC_PATCH "${SOLAR_OS_PROJECT_DIR}/scripts/patch_usb_msc.py")
    set(SOLAR_OS_USB_MSC_GENERATED "${SOLAR_OS_GENERATED_DIR}/usb_msc")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${SOLAR_OS_USB_MSC_PATCH}" "${SOLAR_OS_USB_MSC_DIR}/src/msc_host.c"
        "${SOLAR_OS_USB_MSC_DIR}/src/msc_scsi_bot.c")
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${SOLAR_OS_USB_MSC_PATCH}"
        "${SOLAR_OS_USB_MSC_DIR}" "${SOLAR_OS_USB_MSC_GENERATED}"
        RESULT_VARIABLE SOLAR_OS_USB_MSC_PATCH_RESULT)
    if(NOT SOLAR_OS_USB_MSC_PATCH_RESULT EQUAL 0)
        message(FATAL_ERROR "SolarOS USB MSC patch failed")
    endif()
    get_target_property(SOLAR_OS_USB_MSC_SOURCES ${SOLAR_OS_USB_MSC_LIB} SOURCES)
    set(SOLAR_OS_USB_MSC_PATCHED_SOURCES)
    foreach(SOLAR_OS_USB_MSC_SOURCE IN LISTS SOLAR_OS_USB_MSC_SOURCES)
        get_filename_component(SOLAR_OS_USB_MSC_NAME "${SOLAR_OS_USB_MSC_SOURCE}" NAME)
        if(SOLAR_OS_USB_MSC_NAME STREQUAL "msc_host.c" OR SOLAR_OS_USB_MSC_NAME STREQUAL "msc_scsi_bot.c")
            list(APPEND SOLAR_OS_USB_MSC_PATCHED_SOURCES "${SOLAR_OS_USB_MSC_GENERATED}/${SOLAR_OS_USB_MSC_NAME}")
        elseif(IS_ABSOLUTE "${SOLAR_OS_USB_MSC_SOURCE}")
            list(APPEND SOLAR_OS_USB_MSC_PATCHED_SOURCES "${SOLAR_OS_USB_MSC_SOURCE}")
        else()
            list(APPEND SOLAR_OS_USB_MSC_PATCHED_SOURCES "${SOLAR_OS_USB_MSC_DIR}/${SOLAR_OS_USB_MSC_SOURCE}")
        endif()
    endforeach()
    set_property(TARGET ${SOLAR_OS_USB_MSC_LIB} PROPERTY SOURCES ${SOLAR_OS_USB_MSC_PATCHED_SOURCES})
    target_include_directories(${SOLAR_OS_USB_MSC_LIB} PRIVATE "${SOLAR_OS_PROJECT_DIR}/src/drivers")
    target_include_directories(${COMPONENT_LIB} PRIVATE "${SOLAR_OS_USB_MSC_DIR}/private_include")
endif()

if(SOLAR_OS_PACKAGE_BHI260AP)
    target_add_binary_data(${COMPONENT_LIB} "vendor/bhy2/BHI260AP.fw" BINARY)
endif()

if(SOLAR_OS_PACKAGE_SERVICE_MPEG)
    set_source_files_properties(services/solar_os_mpeg.c
        services/solar_os_mpeg_raster.c PROPERTIES COMPILE_OPTIONS "-O2")
endif()

# Frame rotation and DMA row staging are hot paths on the SPI color displays.
set_source_files_properties(drivers/tft_ili9341.c PROPERTIES COMPILE_OPTIONS "-O2")

target_compile_definitions(${COMPONENT_LIB} PRIVATE
    ${SOLAR_OS_BOARD_DEFINE}=1
    ${SOLAR_OS_BOARD_CAPABILITY_DEFINES}
    ${SOLAR_OS_BOARD_COMPILE_DEFINITIONS}
    ${SOLAR_OS_BOARD_STORAGE_DEFINES}
    SOLAR_OS_BOARD_PSRAM_BYTES=${SOLAR_OS_BOARD_PSRAM_BYTES}
    SOLAR_OS_BOARD_TARGET="${SOLAR_OS_BOARD_ID}"
    SOLAR_OS_VERSION="${SOLAR_OS_VERSION}"
    SOLAR_OS_FLAVOR_STAMP="${SOLAR_OS_FLAVOR_STAMP}"
)
if(SOLAR_OS_MODULE_REPOSITORY_URL)
    if(NOT SOLAR_OS_MODULE_REPOSITORY_URL MATCHES "^https?://[A-Za-z0-9:/._%~-]+$")
        message(FATAL_ERROR "Invalid SolarOS module repository URL")
    endif()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE
        SOLAR_OS_MODULE_REPOSITORY_URL="${SOLAR_OS_MODULE_REPOSITORY_URL}")
endif()

if(SOLAR_OS_BOARD_GENERATED)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE
        SOLAR_OS_BOARD_GENERATED=1
    )
endif()


if(SOLAR_OS_PACKAGE_SERVICE_SC2)
    # SC2 SHA-256/HMAC on the mbedTLS backend (see protocol/sc2/README.md).
    if(IDF_VERSION_MAJOR GREATER_EQUAL 6)
        target_compile_definitions(${COMPONENT_LIB} PRIVATE SC2_USE_PSA=1)
    else()
        target_compile_definitions(${COMPONENT_LIB} PRIVATE SC2_USE_MBEDTLS=1)
    endif()
    # No PSRAM: SC2's low-RAM profile (protocol/sc2/README.md).
    if(NOT CONFIG_SPIRAM)
        target_compile_definitions(${COMPONENT_LIB} PRIVATE SC2_LOW_RAM=1)
    endif()
endif()
