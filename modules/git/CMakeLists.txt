cmake_minimum_required(VERSION 3.18)
if(NOT IDF_TARGET)
    set(IDF_TARGET esp32s3)
endif()
set(arch_flags)
if(IDF_TARGET STREQUAL "esp32p4" OR IDF_TARGET STREQUAL "esp32s31")
    find_program(GIT_CC NAMES riscv32-esp-elf-gcc REQUIRED)
    set(march rv32imafc_zicsr_zifencei)
    if(IDF_TARGET STREQUAL "esp32s31")
        set(march rv32imafcb_zicsr_zifencei)
    endif()
    set(arch_flags "-march=${march}" -mabi=ilp32f -mno-relax)
else()
    find_program(GIT_CC NAMES xtensa-esp32s3-elf-gcc REQUIRED)
endif()
set(CMAKE_C_COMPILER "${GIT_CC}")
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
project(solaros_git C)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
if(NOT SOLAROS_FIRMWARE_PROJECT_DIR)
    get_filename_component(SOLAROS_FIRMWARE_PROJECT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
endif()
set(component "${SOLAROS_FIRMWARE_PROJECT_DIR}/components/solaros_git")
set(SOLAR_OS_GIT_NATIVE ON)
set(SOLAROS_GIT_SOURCE_DIR "" CACHE PATH "Existing pinned libgit2 source checkout")
if(SOLAROS_GIT_SOURCE_DIR)
    set(git_src "${SOLAROS_GIT_SOURCE_DIR}")
else()
    include(FetchContent)
    if(POLICY CMP0169)
        cmake_policy(SET CMP0169 OLD)
    endif()
    FetchContent_Declare(git_upstream
        URL https://codeload.github.com/libgit2/libgit2/tar.gz/49e408b3208bc3093757a1c2db938d3590f3f412
        URL_HASH SHA256=173c45822177d73bb1a97555d864ad04a3e0486eb0bc3455443a4669a35d8aa2)
    FetchContent_Populate(git_upstream)
    set(git_src "${git_upstream_SOURCE_DIR}")
endif()
include("${component}/sources.cmake")
list(FILTER git_sources EXCLUDE REGEX "/streams/socket\\.c$")
set_source_files_properties("${git_src}/deps/zlib/zutil.c" PROPERTIES COMPILE_DEFINITIONS MY_ZCALLOC)
add_library(git_objects OBJECT ${git_sources}
    "${component}/solar_os_git_port.c" "${component}/solar_os_git_state.c"
    socket_port.c)
target_compile_options(git_objects PRIVATE "-include${component}/solar_os_git_port.h"
    -Wno-unused-function -Wno-unused-variable -Werror=frame-larger-than=16384)
target_compile_definitions(git_objects PRIVATE
    NO_MMAP NO_READDIR_R GIT_DISABLE_DEPRECATE_WARNINGS
    HAVE_CONFIG_H PCRE2_CODE_UNIT_WIDTH=8 PCRE2_STATIC PCRE2_EXPORT=
    PCRE2_EXP_DECL= PCRE2_EXP_DEFN= NO_VIZ STDC NO_GZIP
    HAVE_SYS_TYPES_H HAVE_STDINT_H HAVE_STDDEF_H Z_HAVE_UNISTD_H
    SHA1DC_NO_STANDARD_INCLUDES=1 "SHA1DC_CUSTOM_INCLUDE_SHA1_C=\"git2_util.h\""
    "SHA1DC_CUSTOM_INCLUDE_UBC_CHECK_C=\"git2_util.h\"")
target_include_directories(git_objects PRIVATE "${git_gen}"
    "${git_src}/src/libgit2" "${git_src}/src/libgit2/transports" "${git_src}/src/util"
    "${git_src}/deps/llhttp" "${git_src}/deps/pcre2" "${git_src}/deps/zlib" "${git_src}/deps/xdiff")
add_library(git_application OBJECT main.c platform.c fs_port.c
    "${SOLAROS_FIRMWARE_PROJECT_DIR}/src/apps/solar_os_git.c"
    "${SOLAROS_FIRMWARE_PROJECT_DIR}/src/apps/solar_os_git_transport.c")
foreach(target git_objects git_application)
    target_compile_definitions(${target} PRIVATE SOLAR_OS_GIT_NATIVE=1 _GNU_SOURCE)
    target_compile_options(${target} PRIVATE ${arch_flags} -Os -fPIC -fvisibility=hidden
        -ffunction-sections -fdata-sections -fno-unwind-tables -fno-asynchronous-unwind-tables)
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/compat" "${component}/include" "${git_gen}"
        "${git_src}/include" "${SOLAROS_FIRMWARE_PROJECT_DIR}/include"
        "${SOLAROS_FIRMWARE_PROJECT_DIR}/src/apps")
endforeach()
set(artifact "${CMAKE_CURRENT_BINARY_DIR}/git.app.elf")
add_custom_command(OUTPUT "${artifact}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/link.py"
        --firmware "${SOLAROS_FIRMWARE_PROJECT_DIR}" --cc "${GIT_CC}" --target "${IDF_TARGET}" --output "${artifact}"
        $<TARGET_OBJECTS:git_objects> $<TARGET_OBJECTS:git_application>
    DEPENDS git_objects git_application $<TARGET_OBJECTS:git_objects> $<TARGET_OBJECTS:git_application>
        "${CMAKE_CURRENT_SOURCE_DIR}/link.py" "${CMAKE_CURRENT_SOURCE_DIR}/module.toml"
        "${SOLAROS_FIRMWARE_PROJECT_DIR}/scripts/build_riscv_module_runtime.py"
        "${SOLAROS_FIRMWARE_PROJECT_DIR}/scripts/native_riscv_runtime.c"
        "${SOLAROS_FIRMWARE_PROJECT_DIR}/scripts/native_module/layout.ld"
        "${SOLAROS_FIRMWARE_PROJECT_DIR}/scripts/native_module/verify.py"
    COMMAND_EXPAND_LISTS VERBATIM)
add_custom_target(elf ALL DEPENDS "${artifact}")
