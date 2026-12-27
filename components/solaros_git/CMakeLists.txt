set(git_src "$ENV{SOLAR_OS_LIBGIT2_SOURCE_DIR}")
include("${CMAKE_CURRENT_LIST_DIR}/sources.cmake")
idf_component_register(SRCS ${git_sources} solar_os_git_port.c solar_os_git_state.c
    INCLUDE_DIRS "${git_src}/include" "${git_gen}" include
    PRIV_INCLUDE_DIRS . "${git_src}/src/libgit2" "${git_src}/src/libgit2/transports" "${git_src}/src/util"
        "${git_src}/deps/llhttp" "${git_src}/deps/pcre2" "${git_src}/deps/zlib" "${git_src}/deps/xdiff"
    PRIV_REQUIRES mbedtls esp_hw_support lwip
    LDFRAGMENTS git_memory.lf)
# Use the Git allocator for the bundled zlib's windows and hash tables.
set_source_files_properties("${git_src}/deps/zlib/zutil.c" PROPERTIES
    COMPILE_DEFINITIONS MY_ZCALLOC)
target_compile_options(${COMPONENT_LIB} PRIVATE
    "-include${CMAKE_CURRENT_LIST_DIR}/solar_os_git_port.h"
    -Wno-error -Wno-unused-function -Wno-unused-variable
    -Werror=frame-larger-than=16384)
target_compile_definitions(${COMPONENT_LIB} PRIVATE
    NO_MMAP NO_READDIR_R GIT_DISABLE_DEPRECATE_WARNINGS
    HAVE_CONFIG_H PCRE2_CODE_UNIT_WIDTH=8 PCRE2_STATIC PCRE2_EXPORT=
    PCRE2_EXP_DECL= PCRE2_EXP_DEFN= NO_VIZ STDC NO_GZIP
    HAVE_SYS_TYPES_H HAVE_STDINT_H HAVE_STDDEF_H Z_HAVE_UNISTD_H
    SHA1DC_NO_STANDARD_INCLUDES=1 "SHA1DC_CUSTOM_INCLUDE_SHA1_C=\"git2_util.h\""
    "SHA1DC_CUSTOM_INCLUDE_UBC_CHECK_C=\"git2_util.h\"")
# PlatformIO's source scanner does not track a forced include as a dependency.
# Changing the port header must invalidate every library object on that path.
file(SHA256 "${CMAKE_CURRENT_LIST_DIR}/solar_os_git_port.h" git_port_revision)
file(SHA256 "${CMAKE_CURRENT_LIST_DIR}/include/solar_os_git_state.h" git_state_revision)
string(SHA256 git_port_revision "${git_port_revision}${git_state_revision}")
target_compile_definitions(${COMPONENT_LIB} PRIVATE "SOLAR_OS_GIT_PORT_REVISION=${git_port_revision}")
