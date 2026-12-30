#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <openssl/sha.h>
#include <sys/stat.h>
#include <unistd.h>
#include "nvs.h"
#include "solar_os_http_client.h"
#include "solar_os_http_policy.h"
#include "solar_os_module_packages.h"
#define SOLAR_OS_VERSION "1.2.3"
#ifndef CONFIG_IDF_TARGET
#define CONFIG_IDF_TARGET "esp32s3"
#define TARGET_SUFFIX ""
#else
#define TARGET_SUFFIX "/" CONFIG_IDF_TARGET
#endif
#define SOLAR_OS_MODULE_REPOSITORY_URL "https://example.invalid"
#define SOLAR_OS_OTA_PUBLIC_KEY_PEM "valid"
#define SOLAR_OS_CRYPTO_SHA256_LEN 32
#define SOLAR_OS_CRYPTO_SHA256_HEX_LEN 65
/* LIMITS */
#define SOLAR_OS_MEMORY_EXTERNAL_REQUIRED 1
#define SOLAR_OS_LOGW(...) ((void)0)
#define portENTER_CRITICAL(p) ((void)(p))
#define portEXIT_CRITICAL(p) ((void)(p))
static int module_catalog_cache_lock;
static struct { size_t count; char ids[SOLAR_OS_MODULE_PACKAGE_COUNT_MAX][32]; } module_catalog_id_cache;
static atomic_bool module_operation_running;
static atomic_flag module_catalog_busy = ATOMIC_FLAG_INIT;
static atomic_uint module_source_generation;
static bool fail_write, fail_publish, installed;
static unsigned allocations, signature_checks, parses;
static const char *repo_url = SOLAR_OS_MODULE_REPOSITORY_URL;
static const char *repo_signature = SOLAR_OS_OTA_PUBLIC_KEY_PEM;
static char saved_source[1024];
static size_t saved_source_size;
static bool fail_source_write;
size_t strlcpy(char *d,const char *s,size_t n) { size_t len=strlen(s);if(n)snprintf(d,n,"%s",s);return len; }
static void *solar_os_memory_alloc(size_t n,int cls,const char *tag) { (void)cls;(void)tag;void *p=malloc(n);if(p)allocations++;return p; }
static void *solar_os_memory_calloc(size_t n,size_t size,int cls,const char *tag) { void *p=solar_os_memory_alloc(n*size,cls,tag);if(p)memset(p,0,n*size);return p; }
static void solar_os_memory_free(void *p) { if(p){allocations--;free(p);} }
static void module_set_detail(char *d,size_t n,const char *s) { if(d && n)strlcpy(d,s,n); }

esp_err_t nvs_open(const char *ns, nvs_open_mode_t mode, nvs_handle_t *handle)
{
    assert(!strcmp(ns, "pkg"));
    if (mode == NVS_READONLY && !saved_source_size) return ESP_ERR_NVS_NOT_FOUND;
    *handle = 1;
    return ESP_OK;
}
esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *value, size_t *length)
{
    assert(handle == 1 && !strcmp(key, "source_v1") && *length >= saved_source_size);
    memcpy(value, saved_source, saved_source_size);
    *length = saved_source_size;
    return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t handle, const char *key, const void *value, size_t length)
{
    assert(handle == 1 && !strcmp(key, "source_v1") && length <= sizeof(saved_source));
    if (fail_source_write) return ESP_FAIL;
    memcpy(saved_source, value, length);
    saved_source_size = length;
    return ESP_OK;
}
esp_err_t nvs_erase_key(nvs_handle_t handle, const char *key)
{
    assert(handle == 1 && !strcmp(key, "source_v1"));
    if (!saved_source_size) return ESP_ERR_NVS_NOT_FOUND;
    saved_source_size = 0;
    return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t handle) { assert(handle == 1); return ESP_OK; }
void nvs_close(nvs_handle_t handle) { assert(handle == 1); }

static esp_err_t solar_os_crypto_ecdsa_p256_public_key_validate(const char *key)
{
    return !strcmp(key, "dev-key") || !strcmp(key, "other-key") ? ESP_OK : ESP_ERR_INVALID_ARG;
}
static esp_err_t solar_os_crypto_sha256_once(const void *body, size_t len, uint8_t *digest)
{ return SHA256(body, len, digest) ? ESP_OK : ESP_FAIL; }
static esp_err_t solar_os_crypto_bytes_to_hex(const uint8_t *bytes, size_t len, char *out, size_t capacity)
{
    if (len * 2 + 1 > capacity) return ESP_ERR_INVALID_SIZE;
    for (size_t i = 0; i < len; ++i) snprintf(out + i * 2, 3, "%02x", bytes[i]);
    return ESP_OK;
}
bool solar_os_http_origin_parse(const char *url, solar_os_http_origin_t *origin)
{ (void)origin; return !strncmp(url, "https://", 8) && url[8] && url[8] != '/'; }

esp_err_t solar_os_http_perform_buffered(const solar_os_http_request_options_t *options,
    size_t max_body_bytes, solar_os_http_buffered_response_t *response)
{
    if (max_body_bytes > SOLAR_OS_HTTP_BUFFERED_MAX_BODY) return ESP_ERR_INVALID_ARG;
    const char *body = "current";
    char expected[SOLAR_OS_MODULE_PACKAGE_URL_MAX];
    snprintf(expected, sizeof(expected), "%s/" SOLAR_OS_VERSION TARGET_SUFFIX "/catalog.json", repo_url);
    if (strcmp(options->url, expected)) {
        snprintf(expected, sizeof(expected), "%s/" SOLAR_OS_VERSION TARGET_SUFFIX "/catalog.sig", repo_url);
        assert(!strcmp(options->url, expected));
        body = repo_signature;
    }
    response->body_len = strlen(body);
    assert(max_body_bytes > response->body_len);
    response->body = malloc(max_body_bytes);
    assert(response->body);
    memcpy(response->body, body, response->body_len);
    response->response.status_code = 200;
    return ESP_OK;
}

void solar_os_http_buffered_response_clear(solar_os_http_buffered_response_t *response)
{
    free(response->body);
}
/* Keep the cache test independent of the signature algorithm. These adapters
 * enforce that verification precedes parsing and that host checks run on reload. */
static esp_err_t module_verify_catalog_signature(const void *body, size_t n, const char *sig, const char *key)
{ (void)body; (void)n; signature_checks++; return !strcmp(sig, key) ? ESP_OK : ESP_ERR_INVALID_CRC; }
static esp_err_t module_parse_catalog(const void *body, size_t n, const char *url,
    bool require_running_version, solar_os_module_catalog_t *out)
{
    assert(!strncmp(url, "https://", 8));
    ++parses;
    const bool previous = n == 8 && !memcmp(body, "outdated", 8);
    if (previous ? require_running_version : (n != 7 || memcmp(body, "current", 7))) return ESP_ERR_NOT_SUPPORTED;
    out->packages = solar_os_memory_calloc(1, sizeof(*out->packages), 1, "entries");
    if (!out->packages) return ESP_ERR_NO_MEM;
    out->count = 1;
    strcpy(out->host_version, previous ? "1.2.2" : SOLAR_OS_VERSION);
    strcpy(out->packages[0].id, "robot");
    out->packages[0].installed = installed;
    return ESP_OK;
}
esp_err_t solar_os_storage_default_path(const char *r,char *out,size_t n) { return snprintf(out,n,"%s",r)<(int)n?ESP_OK:ESP_ERR_INVALID_SIZE; }
esp_err_t solar_os_storage_makedirs(const char *p,bool ok)
{ (void)ok;(void)mkdir("modules",0700);(void)mkdir("modules/.catalog",0700);return mkdir(p,0700)==0 || access(p,F_OK)==0?ESP_OK:ESP_FAIL; }
esp_err_t solar_os_storage_write_file(const char *p,const void *data,size_t n,bool append)
{ assert(!append);if(fail_write)return ESP_FAIL;FILE *f=fopen(p,"wb");if(!f)return ESP_FAIL;bool good=fwrite(data,1,n,f)==n;return fclose(f)==0 && good?ESP_OK:ESP_FAIL; }
esp_err_t solar_os_storage_read_file(const char *p,void *data,size_t n,size_t *read)
{ FILE *f=fopen(p,"rb");if(!f)return ESP_ERR_NOT_FOUND;*read=fread(data,1,n,f);bool ok=!ferror(f);return fclose(f)==0 && ok?ESP_OK:ESP_FAIL; }
esp_err_t solar_os_storage_stat(const char *p,solar_os_storage_metadata_t *m)
{ struct stat s;if(stat(p,&s))return ESP_ERR_NOT_FOUND;m->size_bytes=s.st_size;m->type=S_ISREG(s.st_mode)?SOLAR_OS_STORAGE_ENTRY_FILE:SOLAR_OS_STORAGE_ENTRY_DIRECTORY;return ESP_OK; }
esp_err_t solar_os_storage_replace_files(const solar_os_storage_replacement_t *items,size_t n)
{ if(fail_publish)return ESP_FAIL;for(size_t i=0;i<n;i++){(void)remove(items[i].backup_path);(void)rename(items[i].active_path,items[i].backup_path);assert(!rename(items[i].staged_path,items[i].active_path));(void)remove(items[i].backup_path);}return ESP_OK; }

/* CACHE */

int main(void) {
    solar_os_module_catalog_t *out=(void*)1;char detail[128];
    module_source_t builtin;
    assert(module_source_read(&builtin) == ESP_OK && !builtin.key[0]);
    assert(solar_os_module_catalog_load(&out,detail,sizeof(detail))==ESP_ERR_NOT_FOUND && !out && !allocations);
    assert(module_catalog_fetch(&out,NULL,NULL,detail,sizeof(detail))==ESP_OK && !detail[0]);
    assert(out->signature_verified && out->count==1 && !out->packages[0].installed);
    solar_os_module_catalog_free(out);
    assert(solar_os_module_catalog_load(&out,detail,sizeof(detail))==ESP_OK);
    assert(out->signature_verified && out->count==1 && !out->packages[0].installed);
    assert(signature_checks==2 && parses==2 && module_catalog_id_cache.count==1);
    solar_os_module_catalog_free(out);assert(!allocations);
    installed=true;
    assert(solar_os_module_catalog_load(&out,detail,sizeof(detail))==ESP_OK && out->packages[0].installed);
    solar_os_module_catalog_free(out);
    fail_write=true;assert(module_catalog_save(&builtin,"broken",6,"invalid",7)==ESP_FAIL);fail_write=false;
    fail_publish=true;assert(module_catalog_save(&builtin,"broken",6,"invalid",7)==ESP_FAIL);fail_publish=false;
    assert(solar_os_module_catalog_load(&out,detail,sizeof(detail))==ESP_OK);solar_os_module_catalog_free(out);
    assert(module_catalog_save(&builtin,"current",7,"invalid",7)==ESP_OK);
    unsigned old_parses=parses;
    assert(solar_os_module_catalog_load(&out,detail,sizeof(detail))==ESP_ERR_INVALID_CRC && !out && parses==old_parses);
    assert(module_catalog_save(&builtin,"outdated",8,"valid",5)==ESP_OK);
    assert(solar_os_module_catalog_load(&out,detail,sizeof(detail))==ESP_OK);
    assert(out->signature_verified && !strcmp(out->host_version, "1.2.2"));
    solar_os_module_catalog_free(out);
    assert(module_catalog_fetch(&out,NULL,NULL,detail,sizeof(detail))==ESP_OK && !detail[0]);
    solar_os_module_catalog_free(out);
    assert(solar_os_module_catalog_load(&out,detail,sizeof(detail))==ESP_OK && out->signature_verified);
    solar_os_module_catalog_free(out);
    char oversized[MODULE_SIGNATURE_MAX_BYTES+1];memset(oversized,'a',sizeof(oversized));
    assert(module_catalog_save(&builtin,"current",7,oversized,sizeof(oversized))==ESP_OK);
    assert(solar_os_module_catalog_load(&out,detail,sizeof(detail))==ESP_ERR_INVALID_SIZE && !out);
    assert(!allocations);
    assert(!atomic_flag_test_and_set(&module_catalog_busy));
    assert(solar_os_module_catalog_load(&out,detail,sizeof(detail))==ESP_ERR_INVALID_STATE && !out);
    assert(module_catalog_fetch(&out,NULL,NULL,detail,sizeof(detail))==ESP_ERR_INVALID_STATE && !out);
    assert(solar_os_module_source_reset() == ESP_ERR_INVALID_STATE);
    atomic_flag_clear(&module_catalog_busy);
    assert(module_catalog_save(&builtin,"current",7,"valid",5)==ESP_OK);
    assert(solar_os_module_catalog_load(&out,detail,sizeof(detail))==ESP_OK);

    assert(solar_os_storage_write_file("dev.pem", "dev-key", 7, false) == ESP_OK);
    assert(solar_os_storage_write_file("other.pem", "other-key", 9, false) == ESP_OK);
    assert(solar_os_storage_write_file("invalid.pem", "invalid", 7, false) == ESP_OK);
    const char *dev = "https://dev.example.invalid/modules";
    const char *mirror = "https://mirror.example.invalid/modules";
    assert(solar_os_module_source_set(dev, "invalid.pem", detail, sizeof(detail)) == ESP_ERR_INVALID_ARG);
    assert(solar_os_module_source_set("https://user@dev.example.invalid", "dev.pem", detail, sizeof(detail)) == ESP_ERR_INVALID_ARG);
    assert(solar_os_module_catalog_is_current(out) && module_catalog_id_cache.count == 1);
    assert(solar_os_module_source_set("https://dev.example.invalid/modules/", "dev.pem", detail, sizeof(detail)) == ESP_OK);
    assert(!solar_os_module_catalog_is_current(out) && module_catalog_id_cache.count == 0);
    solar_os_module_catalog_free(out);
    char url[SOLAR_OS_MODULE_PACKAGE_URL_MAX];
    bool custom = false;
    assert(solar_os_module_source_get(url, sizeof(url), &custom) == ESP_OK && custom && !strcmp(url, dev));
    assert(solar_os_module_catalog_load(&out,detail,sizeof(detail)) == ESP_ERR_NOT_FOUND && !out);
    repo_url = dev;
    assert(module_catalog_fetch(&out, NULL, NULL, detail, sizeof(detail)) == ESP_ERR_INVALID_CRC && !out);
    repo_signature = "dev-key";
    assert(module_catalog_fetch(&out, NULL, NULL, detail, sizeof(detail)) == ESP_OK);
    solar_os_module_catalog_free(out);
    assert(solar_os_module_catalog_load(&out,detail,sizeof(detail)) == ESP_OK);
    solar_os_module_catalog_free(out);

    assert(solar_os_module_source_set(mirror, "dev.pem", detail, sizeof(detail)) == ESP_OK);
    assert(solar_os_module_catalog_load(&out,detail,sizeof(detail)) == ESP_ERR_NOT_FOUND && !out);
    assert(solar_os_module_source_set(dev, "other.pem", detail, sizeof(detail)) == ESP_OK);
    assert(solar_os_module_catalog_load(&out,detail,sizeof(detail)) == ESP_ERR_NOT_FOUND && !out);
    assert(module_catalog_fetch(&out, NULL, NULL, detail, sizeof(detail)) == ESP_ERR_INVALID_CRC && !out);
    fail_source_write = true;
    assert(solar_os_module_source_set(mirror, "dev.pem", detail, sizeof(detail)) == ESP_FAIL);
    assert(solar_os_module_source_get(url, sizeof(url), &custom) == ESP_OK && custom && !strcmp(url, dev));
    atomic_store(&module_operation_running, true);
    assert(solar_os_module_source_reset() == ESP_ERR_INVALID_STATE);
    atomic_store(&module_operation_running, false);
    assert(solar_os_module_source_reset() == ESP_OK);
    assert(solar_os_module_source_get(url, sizeof(url), &custom) == ESP_OK && !custom && !strcmp(url, builtin.url));
    assert(solar_os_module_catalog_load(&out,detail,sizeof(detail)) == ESP_OK);
    solar_os_module_catalog_free(out);
    assert(!allocations);
    puts("pkg catalog: HTTP, signature checks, offline reload, source isolation, reset and failed saves passed");
}
