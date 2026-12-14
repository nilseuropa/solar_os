/* Preserve the built-in repository cache layout. A custom repository can
 * only use a cache written for that exact URL and public key. */
static esp_err_t module_catalog_paths(const module_source_t *source,
    char paths[6][SOLAR_OS_STORAGE_PATH_MAX], char root[SOLAR_OS_STORAGE_PATH_MAX])
{
    char relative[sizeof("modules/.catalog/") + SOLAR_OS_CRYPTO_SHA256_HEX_LEN] = "modules/.catalog";
    if (source->key[0]) {
        uint8_t digest[SOLAR_OS_CRYPTO_SHA256_LEN];
        esp_err_t err = solar_os_crypto_sha256_once(source, sizeof(*source), digest);
        if (err != ESP_OK) return err;
        const size_t suffix = strlen(relative) + 1U;
        relative[suffix - 1U] = '/';
        err = solar_os_crypto_bytes_to_hex(digest, sizeof(digest), relative + suffix, sizeof(relative) - suffix);
        if (err != ESP_OK) return err;
    }
    esp_err_t err = solar_os_storage_default_path(relative, root, SOLAR_OS_STORAGE_PATH_MAX);
    if (err != ESP_OK) return err;
    const char *names[] = {"catalog.json", "catalog.sig", "catalog.json.new",
        "catalog.sig.new", "catalog.json.old", "catalog.sig.old"};
    for (unsigned i = 0; i < 6; ++i) {
        if (snprintf(paths[i], sizeof(paths[i]), "%s/%s", root, names[i]) >= (int)sizeof(paths[i]))
            return ESP_ERR_INVALID_SIZE;
    }
    return ESP_OK;
}

/* The caller holds module_catalog_busy across verification and publication. */
static esp_err_t module_catalog_save(const module_source_t *source, const void *body, size_t body_len,
    const void *signature, size_t signature_len)
{
    char paths[6][SOLAR_OS_STORAGE_PATH_MAX], root[SOLAR_OS_STORAGE_PATH_MAX];
    esp_err_t err = module_catalog_paths(source, paths, root);
    if (err == ESP_OK) err = solar_os_storage_makedirs(root, true);
    if (err == ESP_OK) err = solar_os_storage_write_file(paths[2], body, body_len, false);
    if (err == ESP_OK) err = solar_os_storage_write_file(paths[3], signature, signature_len, false);
    if (err == ESP_OK) {
        const solar_os_storage_replacement_t items[] = {
            {paths[2], paths[0], paths[4]}, {paths[3], paths[1], paths[5]},
        };
        err = solar_os_storage_replace_files(items, 2);
    }
    return err;
}

static esp_err_t module_catalog_read(const char *path, size_t maximum, char **body, size_t *length)
{
    solar_os_storage_metadata_t metadata;
    esp_err_t err = solar_os_storage_stat(path, &metadata);
    if (err != ESP_OK) return err;
    if (metadata.type != SOLAR_OS_STORAGE_ENTRY_FILE || !metadata.size_bytes || metadata.size_bytes > maximum)
        return ESP_ERR_INVALID_SIZE;
    *body = solar_os_memory_alloc((size_t)metadata.size_bytes + 1,
        SOLAR_OS_MEMORY_EXTERNAL_REQUIRED, "modules.catalog.file");
    if (!*body) return ESP_ERR_NO_MEM;
    err = solar_os_storage_read_file(path, *body, (size_t)metadata.size_bytes, length);
    if (err == ESP_OK && *length != metadata.size_bytes) err = ESP_ERR_INVALID_SIZE;
    (*body)[*length] = '\0';
    return err;
}

esp_err_t solar_os_module_catalog_load(solar_os_module_catalog_t **out_catalog,
    char *detail, size_t detail_len)
{
    if (!out_catalog) return ESP_ERR_INVALID_ARG;
    *out_catalog = NULL;
    if (detail && detail_len) *detail = '\0';
    if (atomic_flag_test_and_set(&module_catalog_busy)) return ESP_ERR_INVALID_STATE;
    char paths[6][SOLAR_OS_STORAGE_PATH_MAX], root[SOLAR_OS_STORAGE_PATH_MAX];
    char release_url[SOLAR_OS_MODULE_PACKAGE_URL_MAX];
    char *body = NULL, *signature = NULL;
    size_t body_len = 0, signature_len = 0;
    module_source_t source;
    esp_err_t err = module_source_read(&source);
    if (err != ESP_OK) module_set_detail(detail, detail_len, "could not read package source. Use 'pkg source reset'");
    if (err == ESP_OK) err = module_catalog_paths(&source, paths, root);
    if (err == ESP_OK) err = module_release_url(&source, release_url, sizeof(release_url));
    if (err == ESP_OK) err = module_catalog_read(paths[0], MODULE_CATALOG_MAX_BYTES, &body, &body_len);
    if (err == ESP_OK) err = module_catalog_read(paths[1], MODULE_SIGNATURE_MAX_BYTES, &signature, &signature_len);
    if (err == ESP_OK) err = module_catalog_decode(body, body_len, signature, release_url, &source, out_catalog,
        detail, detail_len);
    solar_os_memory_free(signature);
    solar_os_memory_free(body);
    atomic_flag_clear(&module_catalog_busy);
    return err;
}
