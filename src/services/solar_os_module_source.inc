#define MODULE_SOURCE_NVS_NAMESPACE "pkg"
#define MODULE_SOURCE_NVS_KEY "source_v1"

typedef struct {
    char url[SOLAR_OS_MODULE_PACKAGE_URL_MAX];
    char key[384];
} module_source_t;

static bool module_source_url_valid(const char *url)
{
    /* Reserve space to append the release version and catalog filename. */
    size_t target_suffix = strcmp(CONFIG_IDF_TARGET, "esp32s3") == 0 ? 0 : sizeof("/" CONFIG_IDF_TARGET) - 1;
    if (strlen(url) + target_suffix + sizeof("/" SOLAR_OS_VERSION "/catalog.json") > SOLAR_OS_MODULE_PACKAGE_URL_MAX ||
        strpbrk(url, "?#\\")) return false;
    const char *authority = strstr(url, "://");
    if (!authority) return false;
    authority += 3;
    solar_os_http_origin_t origin;
    return !memchr(authority, '@', strcspn(authority, "/")) && solar_os_http_origin_parse(url, &origin);
}

static esp_err_t module_source_read(module_source_t *source)
{
    memset(source, 0, sizeof(*source));
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(MODULE_SOURCE_NVS_NAMESPACE, NVS_READONLY, &nvs);
    size_t size = sizeof(*source);
    if (err == ESP_OK) {
        err = nvs_get_blob(nvs, MODULE_SOURCE_NVS_KEY, source, &size);
        nvs_close(nvs);
    }
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        strlcpy(source->url, SOLAR_OS_MODULE_REPOSITORY_URL, sizeof(source->url));
        return ESP_OK;
    }
    if (err != ESP_OK) return err;
    if (size != sizeof(*source) || !memchr(source->url, 0, sizeof(source->url)) ||
        !memchr(source->key, 0, sizeof(source->key)) || !module_source_url_valid(source->url))
        return ESP_ERR_INVALID_RESPONSE;
    return solar_os_crypto_ecdsa_p256_public_key_validate(source->key);
}

esp_err_t solar_os_module_source_get(char *url, size_t url_len, bool *custom)
{
    if (!url || !url_len || !custom) return ESP_ERR_INVALID_ARG;
    module_source_t source;
    esp_err_t err = module_source_read(&source);
    if (err != ESP_OK) return err;
    if (strlcpy(url, source.url, url_len) >= url_len) return ESP_ERR_INVALID_SIZE;
    *custom = source.key[0] != '\0';
    return ESP_OK;
}

static esp_err_t module_source_save(const module_source_t *source)
{
    /* Take these in the same order as package install and upgrade. */
    if (atomic_exchange(&module_operation_running, true)) return ESP_ERR_INVALID_STATE;
    if (atomic_flag_test_and_set(&module_catalog_busy)) {
        atomic_store(&module_operation_running, false);
        return ESP_ERR_INVALID_STATE;
    }

    /* Commit the URL and trust key together. No on-disk catalog needs to be
     * deleted or reinterpreted when the source changes. */
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(MODULE_SOURCE_NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        if (source) err = nvs_set_blob(nvs, MODULE_SOURCE_NVS_KEY, source, sizeof(*source));
        else {
            err = nvs_erase_key(nvs, MODULE_SOURCE_NVS_KEY);
            if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
        }
        if (err == ESP_OK) err = nvs_commit(nvs);
        nvs_close(nvs);
    }
    if (err == ESP_OK) {
        portENTER_CRITICAL(&module_catalog_cache_lock);
        module_catalog_id_cache.count = 0;
        portEXIT_CRITICAL(&module_catalog_cache_lock);
        atomic_fetch_add(&module_source_generation, 1U);
    }
    atomic_flag_clear(&module_catalog_busy);
    atomic_store(&module_operation_running, false);
    return err;
}

esp_err_t solar_os_module_source_set(const char *url, const char *key_path,
    char *detail, size_t detail_len)
{
    if (!url || !key_path) return ESP_ERR_INVALID_ARG;
    module_source_t source = {0};
    size_t len = strlen(url);
    while (len && url[len - 1] == '/') --len;
    if (len >= sizeof(source.url)) return ESP_ERR_INVALID_SIZE;
    memcpy(source.url, url, len);
    if (!module_source_url_valid(source.url)) {
        module_set_detail(detail, detail_len, "expected an HTTP(S) repository base URL");
        return ESP_ERR_INVALID_ARG;
    }

    solar_os_storage_metadata_t metadata;
    esp_err_t err = solar_os_storage_stat(key_path, &metadata);
    if (err == ESP_OK && (metadata.type != SOLAR_OS_STORAGE_ENTRY_FILE ||
        !metadata.size_bytes || metadata.size_bytes >= sizeof(source.key))) err = ESP_ERR_INVALID_SIZE;
    size_t key_len = 0;
    if (err == ESP_OK) err = solar_os_storage_read_file(key_path, source.key, sizeof(source.key) - 1U, &key_len);
    if (err == ESP_OK && (key_len != metadata.size_bytes || memchr(source.key, 0, key_len)))
        err = ESP_ERR_INVALID_SIZE;
    if (err == ESP_OK) err = solar_os_crypto_ecdsa_p256_public_key_validate(source.key);
    if (err != ESP_OK) {
        module_set_detail(detail, detail_len, "expected a readable ECDSA P-256 public key PEM file");
        return err;
    }
    return module_source_save(&source);
}

esp_err_t solar_os_module_source_reset(void)
{
    return module_source_save(NULL);
}

bool solar_os_module_catalog_is_current(const solar_os_module_catalog_t *catalog)
{
    return catalog && catalog->source_generation == atomic_load(&module_source_generation);
}
