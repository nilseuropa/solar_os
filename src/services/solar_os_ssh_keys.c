#include "solar_os_ssh_keys.h"

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "mbedtls/base64.h"
#include "mbedtls/pk.h"
#include "mbedtls/platform_util.h"
#include "solar_os_crypto.h"
#include "solar_os_identity.h"
#include "solar_os_memory.h"
#include "solar_os_storage.h"
#if defined(SOLAR_OS_SDK_PSA_CRYPTO)
#include "mbedtls/asn1.h"
#else
#include "mbedtls/rsa.h"
#endif

#define SSH_KEYS_DIR ".ssh"
#define SSH_KEYS_PRIVATE "id_rsa"
#define SSH_KEYS_PUBLIC "id_rsa.pub"
#define SSH_KEYS_PRIVATE_PEM_MAX 8192
#define SSH_KEYS_PUBLIC_BLOB_MAX 768
#define SSH_KEYS_PUBLIC_B64_MAX 1024
#define SSH_KEYS_PUBLIC_LINE_MAX (SSH_KEYS_PUBLIC_B64_MAX + SOLAR_OS_IDENTITY_USER_MAX + SOLAR_OS_IDENTITY_HOSTNAME_MAX + 16)

typedef struct {
    uint8_t blob[SSH_KEYS_PUBLIC_BLOB_MAX];
    uint8_t b64[SSH_KEYS_PUBLIC_B64_MAX];
    char comment[SOLAR_OS_IDENTITY_USER_MAX + SOLAR_OS_IDENTITY_HOSTNAME_MAX + 2];
    char line[SSH_KEYS_PUBLIC_LINE_MAX];
    uint8_t public_tmp[SSH_KEYS_PUBLIC_BLOB_MAX];
} ssh_keys_public_write_work_t;

#if defined(SOLAR_OS_SDK_PSA_CRYPTO)
typedef mbedtls_svc_key_id_t ssh_rsa_public_key_t;
#else
typedef const mbedtls_pk_context *ssh_rsa_public_key_t;
#endif

static void *ssh_keys_calloc(size_t size)
{
    return solar_os_memory_calloc(1,
                                  size,
                                  SOLAR_OS_MEMORY_TRANSIENT,
                                  "ssh.keys");
}

static bool file_exists(const char *path, uint32_t *size)
{
    struct stat st;
    if (path == NULL || stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        if (size != NULL) {
            *size = 0;
        }
        return false;
    }

    if (size != NULL) {
        *size = st.st_size > 0 ? (uint32_t)st.st_size : 0;
    }
    return true;
}

static esp_err_t ssh_keys_dir(char *path, size_t path_len)
{
    if (path == NULL || path_len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!solar_os_storage_is_mounted()) {
        return ESP_ERR_INVALID_STATE;
    }

    return solar_os_storage_default_path(SSH_KEYS_DIR, path, path_len);
}

static esp_err_t ensure_ssh_keys_dir(void)
{
    char dir[160];
    esp_err_t ret = ssh_keys_dir(dir, sizeof(dir));
    if (ret != ESP_OK) {
        return ret;
    }

    struct stat st;
    if (stat(dir, &st) == 0) {
        return S_ISDIR(st.st_mode) ? ESP_OK : ESP_ERR_INVALID_STATE;
    }

    if (mkdir(dir, 0777) == 0 || errno == EEXIST) {
        return ESP_OK;
    }
    return ESP_FAIL;
}

static esp_err_t ssh_key_path(char *path, size_t path_len, const char *name)
{
    char dir[160];
    esp_err_t ret = ssh_keys_dir(dir, sizeof(dir));
    if (ret != ESP_OK) {
        return ret;
    }

    const int written = snprintf(path, path_len, "%s/%s", dir, name);
    if (written < 0 || (size_t)written >= path_len) {
        return ESP_ERR_INVALID_SIZE;
    }
    return ESP_OK;
}

esp_err_t solar_os_ssh_keys_default_paths(char *private_key_path,
                                          size_t private_key_path_len,
                                          char *public_key_path,
                                          size_t public_key_path_len)
{
    esp_err_t ret = ESP_OK;
    if (private_key_path != NULL && private_key_path_len > 0) {
        ret = ssh_key_path(private_key_path, private_key_path_len, SSH_KEYS_PRIVATE);
        if (ret != ESP_OK) {
            return ret;
        }
    }
    if (public_key_path != NULL && public_key_path_len > 0) {
        ret = ssh_key_path(public_key_path, public_key_path_len, SSH_KEYS_PUBLIC);
    }
    return ret;
}

bool solar_os_ssh_keys_default_exists(void)
{
    char private_key_path[160];
    char public_key_path[160];
    if (solar_os_ssh_keys_default_paths(private_key_path,
                                        sizeof(private_key_path),
                                        public_key_path,
                                        sizeof(public_key_path)) != ESP_OK) {
        return false;
    }

    return file_exists(private_key_path, NULL) && file_exists(public_key_path, NULL);
}

esp_err_t solar_os_ssh_keys_get_status(solar_os_ssh_key_status_t *status)
{
    if (status == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(status, 0, sizeof(*status));
    esp_err_t ret = solar_os_ssh_keys_default_paths(status->private_key_path,
                                                   sizeof(status->private_key_path),
                                                   status->public_key_path,
                                                   sizeof(status->public_key_path));
    if (ret != ESP_OK) {
        return ret;
    }

    status->private_key_exists =
        file_exists(status->private_key_path, &status->private_key_size);
    status->public_key_exists =
        file_exists(status->public_key_path, &status->public_key_size);
    return ESP_OK;
}

esp_err_t solar_os_ssh_keys_read_public(char *public_key,
                                        size_t public_key_len,
                                        size_t *written)
{
    if (public_key == NULL || public_key_len < 2) {
        return ESP_ERR_INVALID_ARG;
    }

    char path[160];
    esp_err_t ret = solar_os_ssh_keys_default_paths(NULL, 0, path, sizeof(path));
    if (ret != ESP_OK) {
        return ret;
    }

    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return errno == ENOENT ? ESP_ERR_NOT_FOUND : ESP_FAIL;
    }

    size_t length = fread(public_key, 1, public_key_len - 1, file);
    const bool too_large = length == public_key_len - 1 && fgetc(file) != EOF;
    const bool read_failed = ferror(file) != 0;
    const int close_ret = fclose(file);
    if (too_large) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (read_failed || close_ret != 0) {
        return ESP_FAIL;
    }

    while (length > 0 &&
           (public_key[length - 1] == '\n' || public_key[length - 1] == '\r')) {
        length--;
    }
    public_key[length] = '\0';
    if (written != NULL) {
        *written = length;
    }
    return length > 0 ? ESP_OK : ESP_ERR_INVALID_SIZE;
}

static bool put_u32(uint8_t *buffer, size_t buffer_len, size_t *offset, uint32_t value)
{
    if (buffer == NULL || offset == NULL || *offset + 4 > buffer_len) {
        return false;
    }

    buffer[(*offset)++] = (uint8_t)(value >> 24);
    buffer[(*offset)++] = (uint8_t)(value >> 16);
    buffer[(*offset)++] = (uint8_t)(value >> 8);
    buffer[(*offset)++] = (uint8_t)value;
    return true;
}

static bool put_bytes(uint8_t *buffer,
                      size_t buffer_len,
                      size_t *offset,
                      const uint8_t *data,
                      size_t data_len)
{
    if (buffer == NULL || offset == NULL || data == NULL || *offset + data_len > buffer_len) {
        return false;
    }

    memcpy(&buffer[*offset], data, data_len);
    *offset += data_len;
    return true;
}

static bool put_ssh_string(uint8_t *buffer,
                           size_t buffer_len,
                           size_t *offset,
                           const char *value)
{
    const size_t value_len = strlen(value);
    return put_u32(buffer, buffer_len, offset, (uint32_t)value_len) &&
        put_bytes(buffer, buffer_len, offset, (const uint8_t *)value, value_len);
}

#if !defined(SOLAR_OS_SDK_PSA_CRYPTO)
static bool put_ssh_mpint(uint8_t *buffer,
                          size_t buffer_len,
                          size_t *offset,
                          const mbedtls_mpi *value,
                          uint8_t *tmp,
                          size_t tmp_len)
{
    const size_t value_len = mbedtls_mpi_size(value);
    if (tmp == NULL || value_len == 0 || value_len > tmp_len) {
        return false;
    }
    if (mbedtls_mpi_write_binary(value, tmp, value_len) != 0) {
        return false;
    }

    const bool needs_zero_prefix = (tmp[0] & 0x80U) != 0;
    const size_t encoded_len = value_len + (needs_zero_prefix ? 1U : 0U);
    if (!put_u32(buffer, buffer_len, offset, (uint32_t)encoded_len)) {
        return false;
    }
    if (needs_zero_prefix) {
        const uint8_t zero = 0;
        if (!put_bytes(buffer, buffer_len, offset, &zero, 1)) {
            return false;
        }
    }
    return put_bytes(buffer, buffer_len, offset, tmp, value_len);
}
#endif

static esp_err_t write_file(const char *path, const void *data, size_t len)
{
    FILE *file = fopen(path, "w");
    if (file == NULL) {
        return ESP_FAIL;
    }

    const size_t written = fwrite(data, 1, len, file);
    const int close_ret = fclose(file);
    return written == len && close_ret == 0 ? ESP_OK : ESP_FAIL;
}

static bool put_rsa_public_fields(ssh_keys_public_write_work_t *work,
                                  size_t *blob_len,
                                  ssh_rsa_public_key_t key)
{
#if defined(SOLAR_OS_SDK_PSA_CRYPTO)
    size_t der_len = 0;
    if (psa_export_public_key(key, work->public_tmp, sizeof(work->public_tmp),
                               &der_len) != PSA_SUCCESS) {
        return false;
    }

    // PKCS#1 DER encodes the modulus first. SSH uses the same positive
    // integer encoding with a 32-bit length and places the exponent first.
    unsigned char *cursor = work->public_tmp;
    const unsigned char *end = cursor + der_len;
    size_t n_len = 0;
    size_t e_len = 0;
    size_t seq_len = 0;
    if (mbedtls_asn1_get_tag(&cursor, end, &seq_len,
                            MBEDTLS_ASN1_CONSTRUCTED | MBEDTLS_ASN1_SEQUENCE) != 0 ||
        seq_len != (size_t)(end - cursor) ||
        mbedtls_asn1_get_tag(&cursor, end, &n_len, MBEDTLS_ASN1_INTEGER) != 0) {
        return false;
    }
    const unsigned char *n = cursor;
    cursor += n_len;
    if (mbedtls_asn1_get_tag(&cursor, end, &e_len, MBEDTLS_ASN1_INTEGER) != 0 ||
        e_len != (size_t)(end - cursor)) {
        return false;
    }
    return put_u32(work->blob, sizeof(work->blob), blob_len, (uint32_t)e_len) &&
        put_bytes(work->blob, sizeof(work->blob), blob_len, cursor, e_len) &&
        put_u32(work->blob, sizeof(work->blob), blob_len, (uint32_t)n_len) &&
        put_bytes(work->blob, sizeof(work->blob), blob_len, n, n_len);
#else

    mbedtls_mpi n;
    mbedtls_mpi e;
    mbedtls_mpi_init(&n);
    mbedtls_mpi_init(&e);

    const mbedtls_rsa_context *rsa = mbedtls_pk_rsa(*key);
    bool ok = mbedtls_rsa_export(rsa, &n, NULL, NULL, NULL, &e) == 0 &&
        put_ssh_mpint(work->blob,
                      sizeof(work->blob),
                      blob_len,
                      &e,
                      work->public_tmp,
                      sizeof(work->public_tmp)) &&
        put_ssh_mpint(work->blob,
                      sizeof(work->blob),
                      blob_len,
                      &n,
                      work->public_tmp,
                      sizeof(work->public_tmp));

    mbedtls_mpi_free(&n);
    mbedtls_mpi_free(&e);
    return ok;
#endif
}

static esp_err_t write_public_key_file(const char *path, ssh_rsa_public_key_t key)
{
    ssh_keys_public_write_work_t *work = ssh_keys_calloc(sizeof(*work));
    if (work == NULL) {
        return ESP_ERR_NO_MEM;
    }

    size_t blob_len = 0;
    if (!put_ssh_string(work->blob, sizeof(work->blob), &blob_len, "ssh-rsa") ||
        !put_rsa_public_fields(work, &blob_len, key)) {
        solar_os_memory_free(work);
        return ESP_ERR_INVALID_SIZE;
    }

    size_t b64_len = 0;
    int rc = mbedtls_base64_encode(work->b64,
                               sizeof(work->b64),
                               &b64_len,
                               work->blob,
                               blob_len);
    if (rc != 0 || b64_len + 20 > SSH_KEYS_PUBLIC_B64_MAX) {
        solar_os_memory_free(work);
        return ESP_FAIL;
    }

    solar_os_identity_format(work->comment, sizeof(work->comment));
    const int written = snprintf(work->line,
                                 sizeof(work->line),
                                 "ssh-rsa %.*s %s\n",
                                 (int)b64_len,
                                 (const char *)work->b64,
                                 work->comment);
    if (written < 0 || (size_t)written >= sizeof(work->line)) {
        solar_os_memory_free(work);
        return ESP_ERR_INVALID_SIZE;
    }

    const esp_err_t ret = write_file(path, work->line, (size_t)written);
    solar_os_memory_free(work);
    return ret;
}

esp_err_t solar_os_ssh_keys_generate_rsa(uint32_t bits, bool overwrite)
{
    if (bits == 0) {
        bits = SOLAR_OS_SSH_KEY_DEFAULT_BITS;
    }
    if (bits < SOLAR_OS_SSH_KEY_MIN_BITS || bits > SOLAR_OS_SSH_KEY_MAX_BITS ||
        (bits % 1024U) != 0) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t ret = ensure_ssh_keys_dir();
    if (ret != ESP_OK) {
        return ret;
    }

    char private_key_path[160];
    char public_key_path[160];
    ret = solar_os_ssh_keys_default_paths(private_key_path,
                                          sizeof(private_key_path),
                                          public_key_path,
                                          sizeof(public_key_path));
    if (ret != ESP_OK) {
        return ret;
    }

    if (!overwrite &&
        (file_exists(private_key_path, NULL) || file_exists(public_key_path, NULL))) {
        return ESP_ERR_INVALID_STATE;
    }

    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);

#if defined(SOLAR_OS_SDK_PSA_CRYPTO)
    mbedtls_svc_key_id_t key = MBEDTLS_SVC_KEY_ID_INIT;
    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attributes, PSA_KEY_TYPE_RSA_KEY_PAIR);
    psa_set_key_bits(&attributes, bits);
    psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_EXPORT);
    if (psa_crypto_init() != PSA_SUCCESS ||
        psa_generate_key(&attributes, &key) != PSA_SUCCESS ||
        mbedtls_pk_copy_from_psa(key, &pk) != 0) {
        ret = ESP_FAIL;
        goto cleanup;
    }
#else
    solar_os_crypto_rng_t rng = {0};
    ssh_rsa_public_key_t key = &pk;
    ret = solar_os_crypto_rng_init(&rng, "SolarOS sshkey");
    if (ret != ESP_OK) {
        goto cleanup;
    }

    if (mbedtls_pk_setup(&pk, mbedtls_pk_info_from_type(MBEDTLS_PK_RSA)) != 0 ||
        mbedtls_rsa_gen_key(mbedtls_pk_rsa(pk),
                             solar_os_crypto_rng_mbedtls,
                             &rng,
                             bits,
                             65537) != 0) {
        ret = ESP_FAIL;
        goto cleanup;
    }
#endif

    unsigned char *private_pem = ssh_keys_calloc(SSH_KEYS_PRIVATE_PEM_MAX);
    if (private_pem == NULL) {
        ret = ESP_ERR_NO_MEM;
        goto cleanup;
    }

    const int rc = mbedtls_pk_write_key_pem(&pk, private_pem, SSH_KEYS_PRIVATE_PEM_MAX);
    if (rc != 0) {
        mbedtls_platform_zeroize(private_pem, SSH_KEYS_PRIVATE_PEM_MAX);
        solar_os_memory_free(private_pem);
        ret = ESP_FAIL;
        goto cleanup;
    }

    ret = write_file(private_key_path, private_pem, strlen((const char *)private_pem));
    mbedtls_platform_zeroize(private_pem, SSH_KEYS_PRIVATE_PEM_MAX);
    solar_os_memory_free(private_pem);
    if (ret != ESP_OK) {
        (void)unlink(private_key_path);
        (void)unlink(public_key_path);
        goto cleanup;
    }

    ret = write_public_key_file(public_key_path, key);
    if (ret != ESP_OK) {
        (void)unlink(private_key_path);
        (void)unlink(public_key_path);
        goto cleanup;
    }

cleanup:
    mbedtls_pk_free(&pk);
#if defined(SOLAR_OS_SDK_PSA_CRYPTO)
    psa_destroy_key(key);
#else
    solar_os_crypto_rng_free(&rng);
#endif
    return ret;
}

esp_err_t solar_os_ssh_keys_remove_default(void)
{
    char private_key_path[160];
    char public_key_path[160];
    esp_err_t ret = solar_os_ssh_keys_default_paths(private_key_path,
                                                   sizeof(private_key_path),
                                                   public_key_path,
                                                   sizeof(public_key_path));
    if (ret != ESP_OK) {
        return ret;
    }

    bool removed = false;
    if (unlink(private_key_path) == 0) {
        removed = true;
    } else if (errno != ENOENT) {
        return ESP_FAIL;
    }
    if (unlink(public_key_path) == 0) {
        removed = true;
    } else if (errno != ENOENT) {
        return ESP_FAIL;
    }

    return removed ? ESP_OK : ESP_ERR_NOT_FOUND;
}
