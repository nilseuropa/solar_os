typedef struct {
    solar_os_module_type_t type;
    char id[SOLAR_OS_MODULE_PACKAGE_ID_MAX];
    bool deactivated;
} module_bundle_member_t;

typedef struct {
    const char *root;
    solar_os_module_type_t type;
    size_t count;
    esp_err_t error;
    module_bundle_member_t members[SOLAR_OS_MODULE_PACKAGE_COUNT_MAX];
} module_bundle_removal_t;

static bool module_bundle_collect_member(const char *id, void *user)
{
    module_bundle_removal_t *bundle = user;
    if (!strcmp(id, bundle->root)) return true;
    solar_os_module_receipt_t receipt;
    char owner[SOLAR_OS_MODULE_PACKAGE_ID_MAX];
    const esp_err_t error = module_receipt_read(bundle->type, id, &receipt, owner);
    if (error == ESP_ERR_NOT_FOUND || error == ESP_ERR_INVALID_SIZE || error == ESP_ERR_INVALID_RESPONSE)
        return true;
    if (error != ESP_OK) {
        bundle->error = error;
        return false;
    }
    if (strcmp(owner, bundle->root)) return true;
    if (bundle->count == SOLAR_OS_MODULE_PACKAGE_COUNT_MAX) {
        bundle->error = ESP_ERR_INVALID_SIZE;
        return false;
    }
    module_bundle_member_t *member = &bundle->members[bundle->count++];
    member->type = bundle->type;
    strlcpy(member->id, id, sizeof(member->id));
    return true;
}

static esp_err_t module_bundle_remove(solar_os_module_type_t type, const char *id,
    char *detail, size_t detail_len)
{
    module_bundle_removal_t *bundle = solar_os_memory_calloc(1, sizeof(*bundle),
        SOLAR_OS_MEMORY_EXTERNAL_REQUIRED, "modules.bundle.remove");
    if (!bundle) return ESP_ERR_NO_MEM;
    bundle->root = id;
    bundle->members[0].type = type;
    strlcpy(bundle->members[0].id, id, sizeof(bundle->members[0].id));
    bundle->count = 1U;
    esp_err_t err = ESP_OK;
    for (bundle->type = SOLAR_OS_MODULE_TYPE_APP;
         bundle->type < SOLAR_OS_MODULE_TYPE_LIBRARY && err == ESP_OK; bundle->type++) {
        err = solar_os_module_package_foreach_installed(bundle->type, module_bundle_collect_member, bundle);
        if (err == ESP_OK) err = bundle->error;
    }
    if (err != ESP_OK) {
        solar_os_memory_free(bundle);
        return err;
    }

    typedef struct { char path[4][SOLAR_OS_STORAGE_PATH_MAX]; } module_bundle_paths_t;
    module_bundle_paths_t *paths = solar_os_memory_calloc(bundle->count, sizeof(*paths),
        SOLAR_OS_MEMORY_EXTERNAL_REQUIRED, "modules.bundle.remove.paths");
    solar_os_storage_replacement_t *items = solar_os_memory_calloc(bundle->count * 2U, sizeof(*items),
        SOLAR_OS_MEMORY_EXTERNAL_REQUIRED, "modules.bundle.remove.files");
    if (!paths || !items) { err = ESP_ERR_NO_MEM; goto done; }
    for (size_t i = 0; i < bundle->count; i++) {
        module_bundle_member_t *member = &bundle->members[i];
        char (*p)[SOLAR_OS_STORAGE_PATH_MAX] = paths[i].path;
        if (member->type == SOLAR_OS_MODULE_TYPE_APP && solar_os_native_foreground_active(member->id)) {
            module_set_detail(detail, detail_len, "close the app session before removing its bundle");
            err = ESP_ERR_INVALID_STATE;
            goto done;
        }
        err = solar_os_module_package_path(member->type, member->id, p[0], sizeof(p[0]));
        if (err == ESP_OK) err = module_receipt_path(member->type, member->id, p[1], sizeof(p[1]));
        if (err == ESP_OK) err = solar_os_storage_sibling_path(p[0], ".bak", p[2], sizeof(p[2]));
        if (err == ESP_OK) err = solar_os_storage_sibling_path(p[1], ".bak", p[3], sizeof(p[3]));
        if (err != ESP_OK) goto done;
        items[2U * i] = (solar_os_storage_replacement_t){NULL, p[0], p[2]};
        items[2U * i + 1U] = (solar_os_storage_replacement_t){NULL, p[1], p[3]};
    }
    for (size_t i = 0; i < bundle->count; i++) {
        module_bundle_member_t *member = &bundle->members[i];
        if (member->type == SOLAR_OS_MODULE_TYPE_APP ||
            !solar_os_native_module_active(member->type, member->id)) continue;
        err = solar_os_native_module_deactivate(member->type, member->id, detail, detail_len);
        if (err != ESP_OK) goto done;
        member->deactivated = true;
    }
    err = solar_os_storage_replace_files(items, bundle->count * 2U);
    if (err != ESP_OK) module_set_detail(detail, detail_len, "could not remove the bundle");

done:
    if (err != ESP_OK)
        for (size_t i = bundle->count; i > 0; i--) {
            const module_bundle_member_t *member = &bundle->members[i - 1U];
            if (member->deactivated &&
                solar_os_native_module_activate(member->type, member->id,
                    paths[i - 1U].path[0], NULL, 0) != ESP_OK)
                module_set_detail(detail, detail_len, "bundle removal failed and a module needs reactivation");
        }
    solar_os_memory_free(items);
    solar_os_memory_free(paths);
    solar_os_memory_free(bundle);
    return err;
}
