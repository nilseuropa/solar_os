#include "solar_os_storage.h"

#include <errno.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif

#if defined(CONFIG_FATFS_API_ENCODING_UTF_8) && defined(CONFIG_VFS_SUPPORT_DIR)
#include "ff.h"

_Static_assert(FF_LFN_BUF + 1U == SOLAR_OS_STORAGE_FILENAME_UTF8_MAX,
               "FatFs and SolarOS must agree on directory entry encoding and capacity");

typedef struct {
    char *name;
    size_t capacity;
    size_t length;
} storage_fat_name_t;

/* The VFS readdir callback runs synchronously on the calling task. Capture
 * FatFs output there so the normal VFS mount, locking and lifetime rules apply. */
static __thread storage_fat_name_t *fat_name_output;

FRESULT __real_f_readdir(FF_DIR *directory, FILINFO *info);
FRESULT __wrap_f_readdir(FF_DIR *directory, FILINFO *info)
{
    const FRESULT result = __real_f_readdir(directory, info);
    if (result == FR_OK && info && fat_name_output && info->fname[0]) {
        storage_fat_name_t *output = fat_name_output;
        output->length = strlen(info->fname);
        if (output->length < output->capacity)
            memcpy(output->name, info->fname, output->length + 1U);
    }
    return result;
}
#endif

int solar_os_storage_read_dir(DIR *dir, char *name, size_t capacity, unsigned char *type)
{
    if (!dir || !name || !capacity) {
        errno = EINVAL;
        return -1;
    }
    errno = 0;
#if defined(CONFIG_FATFS_API_ENCODING_UTF_8) && defined(CONFIG_VFS_SUPPORT_DIR)
    storage_fat_name_t output = {.name = name, .capacity = capacity};
    storage_fat_name_t *previous = fat_name_output;
    fat_name_output = &output;
#endif
    const struct dirent *entry = readdir(dir);
#if defined(CONFIG_FATFS_API_ENCODING_UTF_8) && defined(CONFIG_VFS_SUPPORT_DIR)
    fat_name_output = previous;
#endif
    if (!entry) return errno ? -1 : 0;
    if (type) *type = entry->d_type;
#if defined(CONFIG_FATFS_API_ENCODING_UTF_8) && defined(CONFIG_VFS_SUPPORT_DIR)
    if (output.length) {
        if (output.length < capacity) return 1;
    } else
#endif
    {
        const size_t length = strlen(entry->d_name);
        if (length < capacity) {
            memcpy(name, entry->d_name, length + 1U);
            return 1;
        }
    }
    errno = ENAMETOOLONG;
    return -1;
}
