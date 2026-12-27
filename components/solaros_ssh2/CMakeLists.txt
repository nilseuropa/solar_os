if(IDF_VERSION_MAJOR LESS 6)
    idf_component_register()
    return()
endif()

set(libssh2 "$ENV{SOLAR_OS_LIBSSH2_SOURCE_DIR}")
set(sources
    agent.c bcrypt_pbkdf.c chacha.c channel.c cipher-chachapoly.c comp.c crypt.c
    global.c hostkey.c keepalive.c kex.c knownhost.c mac.c mbedtls.c misc.c
    packet.c pem.c poly1305.c publickey.c scp.c session.c sftp.c transport.c
    userauth.c userauth_kbd_packet.c version.c)
list(TRANSFORM sources PREPEND "${libssh2}/src/")
idf_component_register(SRCS ${sources}
    INCLUDE_DIRS "${libssh2}/include"
    PRIV_INCLUDE_DIRS "."
    REQUIRES mbedtls lwip)
target_compile_definitions(${COMPONENT_LIB} PRIVATE HAVE_CONFIG_H LIBSSH2_MBEDTLS)
