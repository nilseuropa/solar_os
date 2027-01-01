from pathlib import Path
import subprocess
import tempfile
import unittest
from host_cc import host_sanitizer_flags, host_section_gc_flags

ROOT = Path(__file__).resolve().parents[1]


class TlsTransportTest(unittest.TestCase):
    def test_verified_connect_partial_transfer_timeout_and_cancel(self):
        with tempfile.TemporaryDirectory() as directory:
            stage = Path(directory)
            (stage / 'esp_tls.h').write_text('''
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>
#include "esp_err.h"
typedef struct esp_tls esp_tls_t;
typedef struct {
    esp_err_t (*crt_bundle_attach)(void *config);
    bool non_block;
    int timeout_ms;
    const unsigned char *cacert_buf;
    unsigned int cacert_bytes;
    const char *common_name;
} esp_tls_cfg_t;
#define ESP_TLS_ERR_SSL_WANT_READ (-10)
#define ESP_TLS_ERR_SSL_WANT_WRITE (-11)
esp_tls_t *esp_tls_init(void);
int esp_tls_conn_destroy(esp_tls_t *);
void *esp_tls_get_ssl_context(esp_tls_t *);
int esp_tls_conn_new_async(const char *, int, int, const esp_tls_cfg_t *, esp_tls_t *);
ssize_t esp_tls_conn_read(esp_tls_t *, void *, size_t);
ssize_t esp_tls_conn_write(esp_tls_t *, const void *, size_t);
''')
            (stage / 'esp_crt_bundle.h').write_text(
                '#include "esp_err.h"\nesp_err_t esp_crt_bundle_attach(void *);\n')
            (stage / 'mbedtls').mkdir()
            (stage / 'mbedtls/ssl.h').write_text('''
#pragma once
#include <stddef.h>
typedef struct { unsigned attempts; unsigned configured; } mbedtls_ssl_context;
typedef struct { unsigned defaults; unsigned authmode; } mbedtls_ssl_config;
#define MBEDTLS_SSL_IS_CLIENT 0
#define MBEDTLS_SSL_TRANSPORT_STREAM 0
#define MBEDTLS_SSL_PRESET_DEFAULT 0
#define MBEDTLS_SSL_VERIFY_REQUIRED 2
#define MBEDTLS_ERR_SSL_WANT_READ (-10)
#define MBEDTLS_ERR_SSL_WANT_WRITE (-11)
void mbedtls_ssl_init(mbedtls_ssl_context *);
void mbedtls_ssl_free(mbedtls_ssl_context *);
void mbedtls_ssl_config_init(mbedtls_ssl_config *);
void mbedtls_ssl_config_free(mbedtls_ssl_config *);
int mbedtls_ssl_config_defaults(mbedtls_ssl_config *, int, int, int);
void mbedtls_ssl_conf_authmode(mbedtls_ssl_config *, int);
void mbedtls_ssl_conf_rng(mbedtls_ssl_config *, int (*)(void *, unsigned char *, size_t), void *);
int mbedtls_ssl_setup(mbedtls_ssl_context *, const mbedtls_ssl_config *);
int mbedtls_ssl_set_hostname(mbedtls_ssl_context *, const char *);
void mbedtls_ssl_set_bio(mbedtls_ssl_context *, void *, int (*)(void *, const unsigned char *, size_t),
    int (*)(void *, unsigned char *, size_t), void *);
int mbedtls_ssl_handshake(mbedtls_ssl_context *);
int mbedtls_ssl_get_max_out_record_payload(const mbedtls_ssl_context *);
int mbedtls_ssl_read(mbedtls_ssl_context *, unsigned char *, size_t);
int mbedtls_ssl_write(mbedtls_ssl_context *, const unsigned char *, size_t);
''')
            (stage / 'mbedtls/net_sockets.h').write_text('''
#pragma once
#include <stddef.h>
typedef struct { int fd; } mbedtls_net_context;
void mbedtls_net_free(mbedtls_net_context *);
int mbedtls_net_send(void *, const unsigned char *, size_t);
int mbedtls_net_recv(void *, unsigned char *, size_t);
''')
            (stage / 'esp_random.h').write_text(
                '#include <stddef.h>\nvoid esp_fill_random(void *, size_t);\n')
            (stage / 'esp_timer.h').write_text('#include <stdint.h>\nint64_t esp_timer_get_time(void);\n')
            binary = stage / 'tls'
            host = ROOT / 'tests/host'
            services = ROOT / 'src/services'
            subprocess.run(['cc', *host_sanitizer_flags(), '-std=c11', '-D_GNU_SOURCE', '-Wall', '-Wextra', '-Werror',
                '-fsanitize=address,undefined', *host_sanitizer_flags(),
                '-I', directory, '-I', str(host),
                '-I', str(ROOT / 'include'), '-I', str(ROOT / 'src'), '-I', str(services),
                str(host / 'tls_transport_test.c'), str(services / 'solar_os_tls.c'),
                '-o', str(binary)], check=True)
            subprocess.run([str(binary)], check=True, timeout=20)
