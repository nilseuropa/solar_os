cmake_minimum_required(VERSION 3.16)

include(FetchContent)
if(POLICY CMP0169)
    cmake_policy(SET CMP0169 OLD)
endif()
FetchContent_Declare(solar_os_libgit2_source
    URL https://codeload.github.com/libgit2/libgit2/tar.gz/49e408b3208bc3093757a1c2db938d3590f3f412
    URL_HASH SHA256=173c45822177d73bb1a97555d864ad04a3e0486eb0bc3455443a4669a35d8aa2
    SOURCE_DIR "${CMAKE_BINARY_DIR}/_deps/libgit2")
FetchContent_GetProperties(solar_os_libgit2_source)
if(NOT solar_os_libgit2_source_POPULATED)
    FetchContent_Populate(solar_os_libgit2_source)
endif()
set(ENV{SOLAR_OS_LIBGIT2_SOURCE_DIR} "${solar_os_libgit2_source_SOURCE_DIR}")
FetchContent_Declare(
    solar_os_picotts_source
    GIT_REPOSITORY https://github.com/DiUS/esp-picotts.git
    GIT_TAG bf1a8df9d2be1e088a03a775d439ac66e18438dc
    GIT_SHALLOW FALSE
    GIT_SUBMODULES ""
    SOURCE_DIR "${CMAKE_BINARY_DIR}/_deps/picotts"
)
FetchContent_GetProperties(solar_os_picotts_source)
if(NOT solar_os_picotts_source_POPULATED)
    FetchContent_Populate(solar_os_picotts_source)
endif()
set(SOLAR_OS_PICOTTS_SOURCE_DIR
    "${solar_os_picotts_source_SOURCE_DIR}"
    CACHE INTERNAL "Pinned PicoTTS source used by the SolarOS component"
)
set(ENV{SOLAR_OS_PICOTTS_SOURCE_DIR} "${solar_os_picotts_source_SOURCE_DIR}")
set(SOLAR_OS_PICOTTS_VOICE_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/picotts_voices"
    CACHE INTERNAL "Versioned PicoTTS runtime voice directory"
)
set(ENV{SOLAR_OS_PICOTTS_VOICE_DIR} "${SOLAR_OS_PICOTTS_VOICE_DIR}")

include(patches/nimble/config_guard.cmake)
solar_os_regenerate_stale_sdkconfig()
include(scripts/cxx_sdkconfig.cmake)
solar_os_enable_required_cxx_exceptions()
include(scripts/usb_host_sdkconfig.cmake)
solar_os_enable_required_usb_hubs()
include(scripts/sdkconfig_minimums.cmake)
solar_os_apply_sdkconfig_minimums()
include(scripts/fatfs_sdkconfig.cmake)
solar_os_enable_fatfs_utf8()
include(scripts/classic_psram_sdkconfig.cmake)
solar_os_enable_classic_psram_workaround()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
if(IDF_VERSION_MAJOR GREATER_EQUAL 6)
    # libssh2's PSA backend is pending upstream release (libssh2#2284).
    FetchContent_Declare(solar_os_libssh2_source
        URL https://codeload.github.com/mike-rogers/libssh2/tar.gz/b6bbdd225eaa9aa546f70ff5a023fcd3694c1f6e
        URL_HASH SHA256=5b5f05cec9f4ce946625b5a24783cd15f098611b9d8d537951ce23a73933daf6
        SOURCE_DIR "${CMAKE_BINARY_DIR}/_deps/libssh2")
    FetchContent_GetProperties(solar_os_libssh2_source)
    if(NOT solar_os_libssh2_source_POPULATED)
        FetchContent_Populate(solar_os_libssh2_source)
    endif()
    set(ENV{SOLAR_OS_LIBSSH2_SOURCE_DIR} "${solar_os_libssh2_source_SOURCE_DIR}")
endif()
idf_build_set_property(COMPILE_DEFINITIONS "MEMP_NUM_PPP_PCB=2" APPEND)
project(solar_os)
get_property(solar_os_lwip_routing GLOBAL PROPERTY SOLAR_OS_LWIP_ROUTING)
if(solar_os_lwip_routing)
    idf_component_get_property(solar_os_lwip lwip COMPONENT_LIB)
    target_compile_definitions(${solar_os_lwip} PRIVATE
        "ESP_IDF_LWIP_HOOK_FILENAME=\"${CMAKE_CURRENT_LIST_DIR}/src/services/solar_os_lwip_hooks.h\"")
    # lwIP calls the hook from outside the application component's link order.
    idf_build_get_property(solar_os_elf EXECUTABLE)
    target_link_options(${solar_os_elf} PRIVATE "-Wl,--undefined=solar_os_lwip_ip4_route_src_hook")
endif()
include(cmake/solar_os_native_api.cmake)
solar_os_check_classic_psram_workaround()
idf_build_get_property(solar_os_elf EXECUTABLE)
# SDK/prebuilt consumers share large PSRAM storage and can release OS-owned
# pointers. Constrained requests and pointers outside the arena retain SDK behavior.
target_link_options(${solar_os_elf} PRIVATE
    "-Wl,--wrap=heap_caps_free" "-Wl,--wrap=free"
    "-Wl,--wrap=heap_caps_malloc" "-Wl,--wrap=heap_caps_calloc"
    "-Wl,--wrap=heap_caps_aligned_alloc" "-Wl,--wrap=heap_caps_aligned_calloc"
    "-Wl,--wrap=heap_caps_realloc" "-Wl,--wrap=heap_caps_get_allocated_size"
    "-Wl,--wrap=heap_caps_malloc_default" "-Wl,--wrap=heap_caps_realloc_default")
include(patches/nimble/overlay.cmake)
include(patches/fatfs/overlay.cmake)
get_property(solar_os_e0470a10 GLOBAL PROPERTY SOLAR_OS_E0470A10)
if(solar_os_e0470a10)
    include(patches/e0470a10/overlay.cmake)
endif()
