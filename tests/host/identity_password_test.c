#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../../src/services/solar_os_identity_password.c"

static identity_password_record_t stored, pending;
static bool present, pending_present, fail_commit, fail_open;
static unsigned reads, random_seed;

void esp_fill_random(void *buffer, size_t length)
{
    uint8_t *bytes = buffer;
    random_seed++;
    for (size_t i = 0; i < length; i++) bytes[i] = (uint8_t)(random_seed + i);
}

esp_err_t nvs_open(const char *name, nvs_open_mode_t mode, nvs_handle_t *handle)
{
    assert(!strcmp(name, "identity"));
    if (fail_open) return ESP_FAIL;
    *handle = 1;
    if (mode == NVS_READONLY) reads++;
    pending = stored;
    pending_present = present;
    return ESP_OK;
}

esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *out, size_t *length)
{
    assert(handle == 1 && !strcmp(key, "password") && *length == sizeof(stored));
    if (!present) return ESP_ERR_NVS_NOT_FOUND;
    memcpy(out, &stored, sizeof(stored));
    return ESP_OK;
}

esp_err_t nvs_set_blob(nvs_handle_t handle, const char *key, const void *value, size_t length)
{
    assert(handle == 1 && !strcmp(key, "password") && length == sizeof(pending));
    memcpy(&pending, value, length);
    pending_present = true;
    return ESP_OK;
}

esp_err_t nvs_erase_key(nvs_handle_t handle, const char *key)
{
    assert(handle == 1 && !strcmp(key, "password"));
    if (!present) return ESP_ERR_NVS_NOT_FOUND;
    memset(&pending, 0, sizeof(pending));
    pending_present = false;
    return ESP_OK;
}

esp_err_t nvs_commit(nvs_handle_t handle)
{
    assert(handle == 1);
    if (fail_commit) return ESP_FAIL;
    stored = pending;
    present = pending_present;
    return ESP_OK;
}

void nvs_close(nvs_handle_t handle) { assert(handle == 1); }

static void reset_cache(void)
{
    password_loaded = false;
    password_configured = false;
    memset(&cached_password, 0, sizeof(cached_password));
}

int main(void)
{
    bool configured = true;
    assert(solar_os_identity_password_status(&configured) == ESP_OK && !configured);
    assert(!solar_os_identity_verify_password("example value"));
    assert(solar_os_identity_set_password("") == ESP_ERR_INVALID_ARG);
    assert(solar_os_identity_set_password("invalid\nvalue") == ESP_ERR_INVALID_ARG);
    assert(solar_os_identity_set_password("example value") == ESP_OK && present);
    assert(solar_os_identity_password_status(&configured) == ESP_OK && configured);
    const unsigned reads_before_login = reads;
    assert(solar_os_identity_verify_password("example value"));
    assert(!solar_os_identity_verify_password("different value"));
    assert(reads == reads_before_login);

    const identity_password_record_t first = stored;
    assert(solar_os_identity_set_password("example value") == ESP_OK);
    assert(memcmp(first.salt, stored.salt, sizeof(stored.salt)) != 0);
    assert(memcmp(first.verifier, stored.verifier, sizeof(stored.verifier)) != 0);
    reset_cache();
    assert(solar_os_identity_password_status(&configured) == ESP_OK && configured);
    assert(solar_os_identity_verify_password("example value"));

    fail_commit = true;
    assert(solar_os_identity_set_password("replacement") == ESP_FAIL);
    assert(solar_os_identity_clear_password() == ESP_FAIL);
    assert(solar_os_identity_verify_password("example value"));
    fail_commit = false;
    assert(solar_os_identity_set_password("replacement") == ESP_OK);
    assert(!solar_os_identity_verify_password("example value"));
    assert(solar_os_identity_verify_password("replacement"));

    assert(solar_os_identity_clear_password() == ESP_OK && !present);
    assert(!solar_os_identity_verify_password("replacement"));
    assert(solar_os_identity_clear_password() == ESP_OK);
    reset_cache();
    fail_open = true;
    assert(solar_os_identity_password_status(&configured) == ESP_FAIL && !configured);
    fail_open = false;
    assert(solar_os_identity_password_status(&configured) == ESP_OK && !configured);
    puts("Identity password persistence and verification passed");
    return 0;
}
