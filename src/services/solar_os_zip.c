#include "solar_os_zip.h"

#include <dirent.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "miniz.h"
#include "solar_os_memory.h"
#include "solar_os_native_client_ui_utf8.h"
#include "solar_os_storage.h"

#define ZIP_LOCAL_FILE_HEADER_SIGNATURE 0x04034b50UL
#define ZIP_CENTRAL_DIRECTORY_SIGNATURE 0x02014b50UL
#define ZIP_END_OF_CENTRAL_DIRECTORY_SIGNATURE 0x06054b50UL

#define ZIP_METHOD_STORE 0U
#define ZIP_METHOD_DEFLATE 8U
#define ZIP_GP_FLAG_ENCRYPTED 0x0001U
#define ZIP_GP_FLAG_UTF8 0x0800U

#define ZIP_LOCAL_HEADER_LEN 30U
#define ZIP_CENTRAL_HEADER_LEN 46U
#define ZIP_EOCD_LEN 22U
#define ZIP_EOCD_SEARCH_MAX (UINT16_MAX + ZIP_EOCD_LEN)
#define ZIP_IO_BUFFER_SIZE 4096U
#define ZIP_INFLATE_DICT_SIZE TINFL_LZ_DICT_SIZE
#define ZIP_NAME_MAX (SOLAR_OS_STORAGE_LONG_PATH_MAX + 1U)
#define ZIP_STAGE_PATH_MAX (SOLAR_OS_STORAGE_LONG_PATH_MAX + 32U)

static atomic_flag zip_writing = ATOMIC_FLAG_INIT;
static uint32_t zip_stage_sequence;

typedef struct {
    char directory[ZIP_STAGE_PATH_MAX];
    char output[ZIP_STAGE_PATH_MAX];
    char backup[ZIP_STAGE_PATH_MAX];
} zip_stage_t;

static void zip_yield(void)
{
    vTaskDelay(pdMS_TO_TICKS(1));
}

typedef struct {
    const char *name;
    uint32_t crc32;
    uint32_t compressed_size;
    uint32_t uncompressed_size;
    uint32_t local_offset;
    uint16_t method;
    bool directory;
} zip_entry_meta_t;

typedef struct {
    FILE *file;
    const char *archive_path;
    const char *stage_directory;
    const solar_os_zip_options_t *options;
    uint8_t *in_buffer;
    uint8_t *out_buffer;
    zip_entry_meta_t *entries;
    size_t entry_count;
    size_t entry_capacity;
} zip_writer_t;

typedef struct {
    char name[ZIP_NAME_MAX];
    uint32_t crc32;
    uint32_t compressed_size;
    uint32_t uncompressed_size;
    uint32_t local_offset;
    uint16_t flags;
    uint32_t external_attributes;
    uint16_t method;
    bool directory;
} zip_reader_entry_t;

typedef struct {
    FILE *file;
    uint16_t entry_count;
    const char *archive_path;
    uint32_t central_offset;
    uint32_t central_size;
} zip_reader_t;

static uint16_t zip_read_le16(const uint8_t *data)
{
    return (uint16_t)data[0] | ((uint16_t)data[1] << 8);
}

static uint32_t zip_read_le32(const uint8_t *data)
{
    return (uint32_t)data[0] |
           ((uint32_t)data[1] << 8) |
           ((uint32_t)data[2] << 16) |
           ((uint32_t)data[3] << 24);
}

static bool zip_write_all(FILE *file, const void *data, size_t len)
{
    return len == 0 || fwrite(data, 1, len, file) == len;
}

static bool zip_write_u16(FILE *file, uint16_t value)
{
    const uint8_t data[2] = {
        (uint8_t)(value & 0xffU),
        (uint8_t)((value >> 8) & 0xffU),
    };
    return zip_write_all(file, data, sizeof(data));
}

static bool zip_write_u32(FILE *file, uint32_t value)
{
    const uint8_t data[4] = {
        (uint8_t)(value & 0xffU),
        (uint8_t)((value >> 8) & 0xffU),
        (uint8_t)((value >> 16) & 0xffU),
        (uint8_t)((value >> 24) & 0xffU),
    };
    return zip_write_all(file, data, sizeof(data));
}

static bool zip_tell_u32(FILE *file, uint32_t *position)
{
    const long offset = ftell(file);
    if (offset < 0 || (unsigned long)offset > UINT32_MAX) {
        return false;
    }

    *position = (uint32_t)offset;
    return true;
}

static void *zip_malloc(size_t size)
{
    return solar_os_memory_alloc(size, SOLAR_OS_MEMORY_TRANSIENT, "zip");
}

static void *zip_calloc(size_t count, size_t size)
{
    return solar_os_memory_calloc(count,
                                  size,
                                  SOLAR_OS_MEMORY_TRANSIENT,
                                  "zip");
}

static const char *zip_path_basename(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

static bool zip_join_path(char *out, size_t out_len, const char *dir, const char *name)
{
    if (out == NULL || out_len == 0 || dir == NULL || name == NULL) {
        return false;
    }

    const size_t dir_len = strlen(dir);
    const int written = (dir_len > 0 && dir[dir_len - 1] == '/') ?
        snprintf(out, out_len, "%s%s", dir, name) :
        snprintf(out, out_len, "%s/%s", dir, name);
    return written >= 0 && (size_t)written < out_len;
}

static bool zip_name_is_safe(const char *name)
{
    if (name == NULL || name[0] == '\0' || name[0] == '/' || name[0] == '\\') {
        return false;
    }

    const char *segment = name;
    while (*segment != '\0') {
        const char *slash = strchr(segment, '/');
        const size_t len = slash != NULL ? (size_t)(slash - segment) : strlen(segment);

        if (len == 0) {
            return slash != NULL && slash[1] == '\0';
        }
        if ((len == 1 && segment[0] == '.') ||
            (len == 2 && segment[0] == '.' && segment[1] == '.') ||
            memchr(segment, '\\', len) != NULL ||
            memchr(segment, ':', len) != NULL) {
            return false;
        }

        if (slash == NULL) {
            break;
        }
        segment = slash + 1;
    }

    return true;
}

static esp_err_t zip_mkdir_p(const char *path)
{
    if (path == NULL || path[0] == '\0') {
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }

    char work[SOLAR_OS_STORAGE_LONG_PATH_MAX];
    char mount[SOLAR_OS_STORAGE_MOUNT_POINT_MAX];
    if (strlcpy(work, path, sizeof(work)) >= sizeof(work) ||
        solar_os_storage_path_mount_point(work, mount, sizeof(mount)) != ESP_OK) {
        errno = ENAMETOOLONG;
        return ESP_ERR_INVALID_SIZE;
    }

    size_t len = strlen(work);
    while (len > strlen(mount) && work[len - 1] == '/') {
        work[--len] = '\0';
    }

    const size_t mount_len = strlen(mount);
    for (char *cursor = work + mount_len; *cursor != '\0'; cursor++) {
        if (*cursor != '/') {
            continue;
        }
        *cursor = '\0';
        if (strlen(work) > mount_len && mkdir(work, 0777) != 0 && errno != EEXIST) {
            const int saved_errno = errno;
            *cursor = '/';
            errno = saved_errno;
            return ESP_FAIL;
        }
        *cursor = '/';
    }

    if (strlen(work) > mount_len && mkdir(work, 0777) != 0 && errno != EEXIST) {
        return ESP_FAIL;
    }
    return ESP_OK;
}

static esp_err_t zip_mkdir_parent(const char *path)
{
    char parent[SOLAR_OS_STORAGE_LONG_PATH_MAX];
    if (path == NULL || strlcpy(parent, path, sizeof(parent)) >= sizeof(parent)) {
        errno = ENAMETOOLONG;
        return ESP_ERR_INVALID_SIZE;
    }

    char *slash = strrchr(parent, '/');
    if (slash == NULL) {
        return ESP_OK;
    }

    char mount[SOLAR_OS_STORAGE_MOUNT_POINT_MAX];
    if (solar_os_storage_path_mount_point(parent, mount, sizeof(mount)) != ESP_OK) {
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }
    if ((size_t)(slash - parent) <= strlen(mount)) {
        return ESP_OK;
    }

    *slash = '\0';
    return zip_mkdir_p(parent);
}

/* A private sibling directory reserves both names on the destination volume.
 * Only a complete archive or a validated entry is published by storage. */
static esp_err_t zip_stage_open(const char *path, zip_stage_t *stage, FILE **file)
{
    *file = NULL;
    const char *slash = strrchr(path, '/');
    if (!slash || !slash[1]) return ESP_ERR_INVALID_ARG;
    for (size_t i = 0; i < 16; i++) {
        const int size = snprintf(stage->directory, sizeof(stage->directory),
            "%.*s/.solarzip-%08lx", (int)(slash - path), path, (unsigned long)++zip_stage_sequence);
        if (size < 0 || (size_t)size >= sizeof(stage->directory)) return ESP_ERR_INVALID_SIZE;
        if (mkdir(stage->directory, 0700) != 0) {
            if (errno == EEXIST) continue;
            return ESP_FAIL;
        }
        if (!zip_join_path(stage->output, sizeof(stage->output), stage->directory, "new") ||
            !zip_join_path(stage->backup, sizeof(stage->backup), stage->directory, "previous")) {
            (void)rmdir(stage->directory);
            return ESP_ERR_INVALID_SIZE;
        }
        *file = fopen(stage->output, "wb");
        if (*file) return ESP_OK;
        const int error = errno;
        (void)rmdir(stage->directory);
        errno = error;
        return ESP_FAIL;
    }
    return ESP_ERR_NO_MEM;
}

static esp_err_t zip_stage_finish(FILE *file, const zip_stage_t *stage,
                                  const char *path, esp_err_t status)
{
    if (status == ESP_OK) status = solar_os_storage_sync_file(file);
    int output_errno = errno;
    if (fclose(file) != 0 && status == ESP_OK) {
        output_errno = errno;
        status = ESP_FAIL;
    }
    if (status == ESP_OK) status = solar_os_storage_check_destination(path);
    if (status == ESP_OK) {
        status = solar_os_storage_replace_file(stage->output, path, stage->backup);
        output_errno = errno;
    }
    if (status != ESP_OK) (void)unlink(stage->output);
    /* A failed rollback can leave the previous file in the private directory. */
    (void)rmdir(stage->directory);
    errno = output_errno;
    return status;
}

static bool zip_cancelled(const solar_os_unzip_options_t *options)
{
    return options && ((options->cancel_flag && *options->cancel_flag) ||
        (options->cancelled && options->cancelled(options->user)));
}

static void zip_report(zip_writer_t *writer,
                       solar_os_zip_event_t event,
                       const char *archive_name,
                       const char *path,
                       uint16_t method,
                       uint32_t compressed_size,
                       uint32_t uncompressed_size)
{
    if (writer == NULL || writer->options == NULL || writer->options->progress == NULL) {
        return;
    }

    const solar_os_zip_event_info_t info = {
        .event = event,
        .archive_name = archive_name,
        .path = path,
        .compressed_size = compressed_size,
        .uncompressed_size = uncompressed_size,
        .method = method,
    };
    writer->options->progress(&info, writer->options->user);
}

static void zip_report_read(const solar_os_unzip_options_t *options,
                            solar_os_zip_event_t event,
                            const char *archive_name,
                            const char *path,
                            uint16_t method,
                            uint32_t compressed_size,
                            uint32_t uncompressed_size)
{
    if (options == NULL || options->progress == NULL) {
        return;
    }

    const solar_os_zip_event_info_t info = {
        .event = event,
        .archive_name = archive_name,
        .path = path,
        .compressed_size = compressed_size,
        .uncompressed_size = uncompressed_size,
        .method = method,
    };
    options->progress(&info, options->user);
}

static esp_err_t zip_writer_add_meta(zip_writer_t *writer, const zip_entry_meta_t *meta)
{
    if (writer->entry_count == writer->entry_capacity) {
        const size_t new_capacity = writer->entry_capacity == 0 ? 16 : writer->entry_capacity * 2;
        zip_entry_meta_t *new_entries = zip_malloc(new_capacity * sizeof(*new_entries));
        if (new_entries == NULL) {
            return ESP_ERR_NO_MEM;
        }
        if (writer->entries != NULL) {
            memcpy(new_entries, writer->entries, writer->entry_count * sizeof(*new_entries));
            solar_os_memory_free(writer->entries);
        }
        writer->entries = new_entries;
        writer->entry_capacity = new_capacity;
    }

    const size_t bytes = strlen(meta->name) + 1U;
    char *name = zip_malloc(bytes);
    if (name == NULL) return ESP_ERR_NO_MEM;
    memcpy(name, meta->name, bytes);
    zip_entry_meta_t *entry = &writer->entries[writer->entry_count++];
    *entry = *meta;
    entry->name = name;
    return ESP_OK;
}

static uint16_t zip_filename_flags(const char *name, size_t length)
{
    for (size_t offset = 0; offset < length;) {
        uint32_t codepoint;
        const size_t bytes = solar_os_ui_utf8_decode_checked(name + offset, length - offset, &codepoint);
        if (bytes == 0) return 0U;
        offset += bytes;
    }
    return ZIP_GP_FLAG_UTF8;
}

static bool zip_write_local_header(FILE *file,
                                   const char *name,
                                   uint16_t method,
                                   uint32_t crc32,
                                   uint32_t compressed_size,
                                   uint32_t uncompressed_size)
{
    const size_t name_len = strlen(name);
    if (name_len > UINT16_MAX) {
        return false;
    }

    return zip_write_u32(file, ZIP_LOCAL_FILE_HEADER_SIGNATURE) &&
           zip_write_u16(file, method == ZIP_METHOD_DEFLATE ? 20 : 10) &&
           zip_write_u16(file, zip_filename_flags(name, name_len)) &&
           zip_write_u16(file, method) &&
           zip_write_u16(file, 0) &&
           zip_write_u16(file, 0) &&
           zip_write_u32(file, crc32) &&
           zip_write_u32(file, compressed_size) &&
           zip_write_u32(file, uncompressed_size) &&
           zip_write_u16(file, (uint16_t)name_len) &&
           zip_write_u16(file, 0) &&
           zip_write_all(file, name, name_len);
}

static bool zip_patch_local_header(FILE *file,
                                   uint32_t local_offset,
                                   uint32_t crc32,
                                   uint32_t compressed_size,
                                   uint32_t uncompressed_size)
{
    if (fseek(file, (long)local_offset + 14L, SEEK_SET) != 0) {
        return false;
    }
    return zip_write_u32(file, crc32) &&
           zip_write_u32(file, compressed_size) &&
           zip_write_u32(file, uncompressed_size) &&
           fseek(file, 0, SEEK_END) == 0;
}

static esp_err_t zip_store_file(zip_writer_t *writer,
                                FILE *source,
                                uint32_t *crc32,
                                uint32_t *compressed_size,
                                uint32_t *uncompressed_size)
{
    *crc32 = MZ_CRC32_INIT;
    *compressed_size = 0;
    *uncompressed_size = 0;

    while (true) {
        const size_t bytes_read = fread(writer->in_buffer, 1, ZIP_IO_BUFFER_SIZE, source);
        if (bytes_read > 0) {
            if (*uncompressed_size > UINT32_MAX - bytes_read ||
                *compressed_size > UINT32_MAX - bytes_read) {
                return ESP_ERR_INVALID_SIZE;
            }
            *crc32 = (uint32_t)mz_crc32(*crc32, writer->in_buffer, bytes_read);
            if (!zip_write_all(writer->file, writer->in_buffer, bytes_read)) {
                return ESP_FAIL;
            }
            *uncompressed_size += (uint32_t)bytes_read;
            *compressed_size += (uint32_t)bytes_read;
            zip_yield();
        }

        if (bytes_read < ZIP_IO_BUFFER_SIZE) {
            return ferror(source) ? ESP_FAIL : ESP_OK;
        }
    }
}

static esp_err_t zip_deflate_file(zip_writer_t *writer,
                                  FILE *source,
                                  uint32_t *crc32,
                                  uint32_t *compressed_size,
                                  uint32_t *uncompressed_size)
{
    tdefl_compressor *compressor = zip_calloc(1, sizeof(*compressor));
    if (compressor == NULL) {
        return ESP_ERR_NO_MEM;
    }

    tdefl_status status =
        tdefl_init(compressor, NULL, NULL, TDEFL_DEFAULT_MAX_PROBES | TDEFL_GREEDY_PARSING_FLAG);
    if (status != TDEFL_STATUS_OKAY) {
        solar_os_memory_free(compressor);
        return ESP_FAIL;
    }

    *crc32 = MZ_CRC32_INIT;
    *compressed_size = 0;
    *uncompressed_size = 0;

    bool eof = false;
    do {
        const size_t bytes_read = fread(writer->in_buffer, 1, ZIP_IO_BUFFER_SIZE, source);
        if (bytes_read < ZIP_IO_BUFFER_SIZE) {
            if (ferror(source)) {
                solar_os_memory_free(compressor);
                return ESP_FAIL;
            }
            eof = true;
        }

        if (*uncompressed_size > UINT32_MAX - bytes_read) {
            solar_os_memory_free(compressor);
            return ESP_ERR_INVALID_SIZE;
        }
        *crc32 = (uint32_t)mz_crc32(*crc32, writer->in_buffer, bytes_read);
        *uncompressed_size += (uint32_t)bytes_read;

        size_t input_pos = 0;
        do {
            size_t in_bytes = bytes_read - input_pos;
            size_t out_bytes = TDEFL_OUT_BUF_SIZE;
            status = tdefl_compress(compressor,
                                    &writer->in_buffer[input_pos],
                                    &in_bytes,
                                    writer->out_buffer,
                                    &out_bytes,
                                    eof ? TDEFL_FINISH : TDEFL_NO_FLUSH);
            input_pos += in_bytes;

            if (out_bytes > 0) {
                if (*compressed_size > UINT32_MAX - out_bytes) {
                    solar_os_memory_free(compressor);
                    return ESP_ERR_INVALID_SIZE;
                }
                if (!zip_write_all(writer->file, writer->out_buffer, out_bytes)) {
                    solar_os_memory_free(compressor);
                    return ESP_FAIL;
                }
                *compressed_size += (uint32_t)out_bytes;
            }

            if (status < TDEFL_STATUS_OKAY) {
                solar_os_memory_free(compressor);
                return ESP_FAIL;
            }
            if (status == TDEFL_STATUS_OKAY && in_bytes == 0 && out_bytes == 0 && !eof) {
                break;
            }
        } while (input_pos < bytes_read || (eof && status != TDEFL_STATUS_DONE));
        zip_yield();
    } while (!eof || status != TDEFL_STATUS_DONE);

    solar_os_memory_free(compressor);
    return ESP_OK;
}

static esp_err_t zip_add_directory_entry(zip_writer_t *writer, const char *archive_name)
{
    char dir_name[ZIP_NAME_MAX];
    const size_t name_len = strlen(archive_name);
    if (name_len + 1 >= sizeof(dir_name)) {
        return ESP_ERR_INVALID_SIZE;
    }
    strlcpy(dir_name, archive_name, sizeof(dir_name));
    if (name_len == 0 || dir_name[name_len - 1] != '/') {
        dir_name[name_len] = '/';
        dir_name[name_len + 1] = '\0';
    }

    zip_entry_meta_t meta = {
        .name = dir_name,
        .method = ZIP_METHOD_STORE,
        .directory = true,
    };
    if (writer->options && writer->options->entry_start) {
        writer->options->entry_start(meta.name, writer->options->user);
    }
    if (!zip_tell_u32(writer->file, &meta.local_offset) ||
        !zip_write_local_header(writer->file, meta.name, meta.method, 0, 0, 0)) {
        return ESP_FAIL;
    }

    esp_err_t ret = zip_writer_add_meta(writer, &meta);
    if (ret == ESP_OK) {
        zip_report(writer, SOLAR_OS_ZIP_EVENT_DIRECTORY, meta.name, NULL, meta.method, 0, 0);
    }
    return ret;
}

static esp_err_t zip_add_file_entry(zip_writer_t *writer,
                                    const char *source_path,
                                    const char *archive_name)
{
    FILE *source = fopen(source_path, "rb");
    if (source == NULL) {
        return ESP_FAIL;
    }

    zip_entry_meta_t meta = {
        .name = archive_name,
        .method = writer->options != NULL && writer->options->store_only ?
            ZIP_METHOD_STORE :
            ZIP_METHOD_DEFLATE,
        .directory = false,
    };
    if (!zip_tell_u32(writer->file, &meta.local_offset) ||
        !zip_write_local_header(writer->file, meta.name, meta.method, 0, 0, 0)) {
        fclose(source);
        return ESP_FAIL;
    }

    if (writer->options && writer->options->entry_start) {
        writer->options->entry_start(meta.name, writer->options->user);
    }
    esp_err_t ret = meta.method == ZIP_METHOD_STORE ?
        zip_store_file(writer,
                       source,
                       &meta.crc32,
                       &meta.compressed_size,
                       &meta.uncompressed_size) :
        zip_deflate_file(writer,
                         source,
                         &meta.crc32,
                         &meta.compressed_size,
                         &meta.uncompressed_size);
    const int source_errno = errno;
    fclose(source);
    if (ret != ESP_OK) {
        errno = source_errno;
        return ret;
    }

    if (!zip_patch_local_header(writer->file,
                                meta.local_offset,
                                meta.crc32,
                                meta.compressed_size,
                                meta.uncompressed_size)) {
        return ESP_FAIL;
    }

    ret = zip_writer_add_meta(writer, &meta);
    if (ret == ESP_OK) {
        zip_report(writer,
                   SOLAR_OS_ZIP_EVENT_ADD,
                   meta.name,
                   source_path,
                   meta.method,
                   meta.compressed_size,
                   meta.uncompressed_size);
    }
    return ret;
}

typedef struct zip_walk_frame {
    struct zip_walk_frame *parent;
    DIR *dir;
    size_t source_length;
    size_t archive_length;
} zip_walk_frame_t;

static esp_err_t zip_add_path(zip_writer_t *writer, const char *source_path, const char *archive_name)
{
    char *source = zip_malloc(SOLAR_OS_STORAGE_LONG_PATH_MAX + ZIP_NAME_MAX +
                              SOLAR_OS_STORAGE_FILENAME_UTF8_MAX);
    if (source == NULL) return ESP_ERR_NO_MEM;
    char *archive = source + SOLAR_OS_STORAGE_LONG_PATH_MAX;
    char *name = archive + ZIP_NAME_MAX;
    strcpy(source, source_path);
    strcpy(archive, archive_name);

    zip_walk_frame_t *top = NULL;
    esp_err_t err = ESP_OK;
    bool visit = true;
    do {
        if (visit && strcmp(source, writer->archive_path) != 0 &&
            strcmp(source, writer->stage_directory) != 0) {
            struct stat st;
            if (!zip_name_is_safe(archive)) {
                err = ESP_ERR_INVALID_ARG;
            } else if (stat(source, &st) != 0) {
                err = ESP_FAIL;
            } else if (!S_ISDIR(st.st_mode)) {
                err = zip_add_file_entry(writer, source, archive);
            } else {
                err = zip_add_directory_entry(writer, archive);
                if (err == ESP_OK) {
                    zip_walk_frame_t *frame = zip_malloc(sizeof(*frame));
                    if (frame == NULL) {
                        err = ESP_ERR_NO_MEM;
                    } else {
                        DIR *dir = opendir(source);
                        if (dir == NULL) {
                            solar_os_memory_free(frame);
                            err = ESP_FAIL;
                        } else {
                            *frame = (zip_walk_frame_t){top, dir, strlen(source), strlen(archive)};
                            top = frame;
                        }
                    }
                }
            }
        }
        visit = false;
        if (err == ESP_OK && top != NULL) {
            source[top->source_length] = '\0';
            archive[top->archive_length] = '\0';
            const int status = solar_os_storage_read_dir(top->dir, name, SOLAR_OS_STORAGE_FILENAME_UTF8_MAX, NULL);
            if (status == 0) {
                closedir(top->dir);
                zip_walk_frame_t *previous = top->parent;
                solar_os_memory_free(top);
                top = previous;
            } else if (status < 0) {
                err = errno == ENAMETOOLONG ? ESP_ERR_INVALID_SIZE : ESP_FAIL;
            } else if (strcmp(name, ".") != 0 && strcmp(name, "..") != 0) {
                if (!solar_os_storage_join_child(source, SOLAR_OS_STORAGE_LONG_PATH_MAX, source, name) ||
                    !solar_os_storage_join_child(archive, ZIP_NAME_MAX - 1U, archive, name)) {
                    err = ESP_ERR_INVALID_SIZE;
                } else {
                    visit = true;
                }
            }
        }
        zip_yield();
    } while (err == ESP_OK && (top != NULL || visit));

    const int saved_errno = errno;
    while (top != NULL) {
        closedir(top->dir);
        zip_walk_frame_t *previous = top->parent;
        solar_os_memory_free(top);
        top = previous;
    }
    solar_os_memory_free(source);
    errno = saved_errno;
    return err;
}

static bool zip_write_central_entry(FILE *file, const zip_entry_meta_t *entry)
{
    const size_t name_len = strlen(entry->name);
    const uint32_t external_attr = entry->directory ? 0x00100000UL : 0;
    if (name_len > UINT16_MAX) {
        return false;
    }

    return zip_write_u32(file, ZIP_CENTRAL_DIRECTORY_SIGNATURE) &&
           zip_write_u16(file, 20) &&
           zip_write_u16(file, entry->method == ZIP_METHOD_DEFLATE ? 20 : 10) &&
           zip_write_u16(file, zip_filename_flags(entry->name, name_len)) &&
           zip_write_u16(file, entry->method) &&
           zip_write_u16(file, 0) &&
           zip_write_u16(file, 0) &&
           zip_write_u32(file, entry->crc32) &&
           zip_write_u32(file, entry->compressed_size) &&
           zip_write_u32(file, entry->uncompressed_size) &&
           zip_write_u16(file, (uint16_t)name_len) &&
           zip_write_u16(file, 0) &&
           zip_write_u16(file, 0) &&
           zip_write_u16(file, 0) &&
           zip_write_u16(file, 0) &&
           zip_write_u32(file, external_attr) &&
           zip_write_u32(file, entry->local_offset) &&
           zip_write_all(file, entry->name, name_len);
}

static esp_err_t zip_writer_finish(zip_writer_t *writer)
{
    uint32_t central_offset = 0;
    uint32_t central_end = 0;
    if (!zip_tell_u32(writer->file, &central_offset)) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (writer->entry_count > UINT16_MAX) {
        return ESP_ERR_INVALID_SIZE;
    }

    for (size_t i = 0; i < writer->entry_count; i++) {
        if (!zip_write_central_entry(writer->file, &writer->entries[i])) {
            return ESP_FAIL;
        }
        zip_yield();
    }

    if (!zip_tell_u32(writer->file, &central_end) || central_end < central_offset) {
        return ESP_ERR_INVALID_SIZE;
    }
    const uint32_t central_size = central_end - central_offset;

    return zip_write_u32(writer->file, ZIP_END_OF_CENTRAL_DIRECTORY_SIGNATURE) &&
           zip_write_u16(writer->file, 0) &&
           zip_write_u16(writer->file, 0) &&
           zip_write_u16(writer->file, (uint16_t)writer->entry_count) &&
           zip_write_u16(writer->file, (uint16_t)writer->entry_count) &&
           zip_write_u32(writer->file, central_size) &&
           zip_write_u32(writer->file, central_offset) &&
           zip_write_u16(writer->file, 0) ? ESP_OK : ESP_FAIL;
}

static esp_err_t zip_reader_open(zip_reader_t *reader, const char *archive_path)
{
    memset(reader, 0, sizeof(*reader));

    reader->archive_path = archive_path;
    reader->file = fopen(archive_path, "rb");
    if (reader->file == NULL) {
        return ESP_FAIL;
    }

    if (fseek(reader->file, 0, SEEK_END) != 0) {
        fclose(reader->file);
        reader->file = NULL;
        return ESP_FAIL;
    }

    const long file_size = ftell(reader->file);
    if (file_size < (long)ZIP_EOCD_LEN) {
        fclose(reader->file);
        reader->file = NULL;
        return ESP_ERR_INVALID_SIZE;
    }

    const size_t search_len = (size_t)((file_size < (long)ZIP_EOCD_SEARCH_MAX) ?
        file_size :
        ZIP_EOCD_SEARCH_MAX);
    uint8_t *tail = zip_malloc(search_len);
    if (tail == NULL) {
        fclose(reader->file);
        reader->file = NULL;
        return ESP_ERR_NO_MEM;
    }

    if (fseek(reader->file, file_size - (long)search_len, SEEK_SET) != 0 ||
        fread(tail, 1, search_len, reader->file) != search_len) {
        solar_os_memory_free(tail);
        fclose(reader->file);
        reader->file = NULL;
        return ESP_FAIL;
    }

    uint8_t *eocd = NULL;
    for (size_t pos = search_len - ZIP_EOCD_LEN + 1; pos > 0; pos--) {
        uint8_t *candidate = &tail[pos - 1];
        if (zip_read_le32(candidate) == ZIP_END_OF_CENTRAL_DIRECTORY_SIGNATURE) {
            const uint16_t comment_len = zip_read_le16(&candidate[20]);
            if ((pos - 1) + ZIP_EOCD_LEN + comment_len == search_len) {
                eocd = candidate;
                break;
            }
        }
    }

    if (eocd == NULL) {
        solar_os_memory_free(tail);
        fclose(reader->file);
        reader->file = NULL;
        return ESP_ERR_NOT_FOUND;
    }

    const uint16_t disk = zip_read_le16(&eocd[4]);
    const uint16_t central_disk = zip_read_le16(&eocd[6]);
    const uint16_t disk_entries = zip_read_le16(&eocd[8]);
    const uint16_t total_entries = zip_read_le16(&eocd[10]);
    reader->central_size = zip_read_le32(&eocd[12]);
    reader->central_offset = zip_read_le32(&eocd[16]);

    solar_os_memory_free(tail);

    if (disk != 0 || central_disk != 0 || disk_entries != total_entries ||
        total_entries == UINT16_MAX ||
        reader->central_size == UINT32_MAX ||
        reader->central_offset == UINT32_MAX ||
        (uint64_t)reader->central_offset + reader->central_size > (uint64_t)file_size) {
        fclose(reader->file);
        reader->file = NULL;
        return ESP_ERR_NOT_SUPPORTED;
    }

    reader->entry_count = total_entries;
    return ESP_OK;
}

static void zip_reader_close(zip_reader_t *reader)
{
    if (reader != NULL && reader->file != NULL) {
        fclose(reader->file);
        reader->file = NULL;
    }
}

static esp_err_t zip_reader_read_central_entry(FILE *file, zip_reader_entry_t *entry)
{
    uint8_t header[ZIP_CENTRAL_HEADER_LEN];
    if (fread(header, 1, sizeof(header), file) != sizeof(header)) {
        return ESP_FAIL;
    }
    if (zip_read_le32(header) != ZIP_CENTRAL_DIRECTORY_SIGNATURE) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    const uint16_t name_len = zip_read_le16(&header[28]);
    const uint16_t extra_len = zip_read_le16(&header[30]);
    const uint16_t comment_len = zip_read_le16(&header[32]);
    if (name_len == 0 || name_len >= sizeof(entry->name)) {
        return ESP_ERR_INVALID_SIZE;
    }

    memset(entry, 0, sizeof(*entry));
    entry->flags = zip_read_le16(&header[8]);
    entry->external_attributes = zip_read_le32(&header[38]);
    entry->method = zip_read_le16(&header[10]);
    entry->crc32 = zip_read_le32(&header[16]);
    entry->compressed_size = zip_read_le32(&header[20]);
    entry->uncompressed_size = zip_read_le32(&header[24]);
    entry->local_offset = zip_read_le32(&header[42]);

    if (fread(entry->name, 1, name_len, file) != name_len) {
        return ESP_FAIL;
    }
    if (memchr(entry->name, '\0', name_len) != NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    entry->name[name_len] = '\0';
    entry->directory = entry->name[name_len - 1] == '/';

    if (fseek(file, (long)extra_len + comment_len, SEEK_CUR) != 0) {
        return ESP_FAIL;
    }

    if (!zip_name_is_safe(entry->name)) {
        return ESP_ERR_INVALID_ARG;
    }
    if ((entry->flags & ZIP_GP_FLAG_ENCRYPTED) != 0 ||
        (entry->method != ZIP_METHOD_STORE && entry->method != ZIP_METHOD_DEFLATE)) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    return ESP_OK;
}

static esp_err_t zip_skip_local_header(FILE *file, const zip_reader_entry_t *entry)
{
    uint8_t header[ZIP_LOCAL_HEADER_LEN];
    if (fseek(file, entry->local_offset, SEEK_SET) != 0 ||
        fread(header, 1, sizeof(header), file) != sizeof(header)) {
        return ESP_FAIL;
    }
    if (zip_read_le32(header) != ZIP_LOCAL_FILE_HEADER_SIGNATURE) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    const uint16_t flags = zip_read_le16(&header[6]);
    const uint16_t method = zip_read_le16(&header[8]);
    const uint16_t name_len = zip_read_le16(&header[26]);
    const uint16_t extra_len = zip_read_le16(&header[28]);
    if ((flags & ZIP_GP_FLAG_ENCRYPTED) != 0 || method != entry->method) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    return fseek(file, (long)name_len + extra_len, SEEK_CUR) == 0 ? ESP_OK : ESP_FAIL;
}

static esp_err_t zip_copy_stored(FILE *archive,
                                 FILE *output,
                                 const zip_reader_entry_t *entry,
                                 uint8_t *buffer,
                                 uint32_t *crc32,
                                 uint32_t *bytes_written,
                                 const solar_os_unzip_options_t *options)
{
    if (entry->compressed_size != entry->uncompressed_size) return ESP_ERR_INVALID_SIZE;
    uint32_t remaining = entry->compressed_size;
    *crc32 = MZ_CRC32_INIT;
    *bytes_written = 0;

    while (remaining > 0) {
        if (zip_cancelled(options)) return ESP_ERR_TIMEOUT;
        const size_t request = remaining > ZIP_IO_BUFFER_SIZE ? ZIP_IO_BUFFER_SIZE : remaining;
        const size_t bytes_read = fread(buffer, 1, request, archive);
        if (bytes_read != request) {
            return ESP_FAIL;
        }
        if (!zip_write_all(output, buffer, bytes_read)) {
            return ESP_FAIL;
        }
        *crc32 = (uint32_t)mz_crc32(*crc32, buffer, bytes_read);
        *bytes_written += (uint32_t)bytes_read;
        remaining -= (uint32_t)bytes_read;
        zip_yield();
    }
    return ESP_OK;
}

#ifdef CONFIG_IDF_TARGET_ESP32
static esp_err_t zip_inflate_full_input(FILE *archive,
                                        const zip_reader_entry_t *entry,
                                        uint8_t *output,
                                        uint32_t *crc32,
                                        uint32_t *bytes_written)
{
    uint8_t *compressed = zip_malloc(entry->compressed_size);
    if (compressed == NULL) {
        return ESP_ERR_NO_MEM;
    }
    const size_t compressed_read =
        fread(compressed, 1, entry->compressed_size, archive);
    if (compressed_read != entry->compressed_size) {
        solar_os_memory_free(compressed);
        return ESP_FAIL;
    }

    const size_t inflated = tinfl_decompress_mem_to_mem(
        output,
        entry->uncompressed_size,
        compressed,
        entry->compressed_size,
        0);
    solar_os_memory_free(compressed);
    if (inflated == TINFL_DECOMPRESS_MEM_TO_MEM_FAILED) {
        return ESP_FAIL;
    }
    if (inflated != entry->uncompressed_size) {
        return ESP_ERR_INVALID_SIZE;
    }

    *crc32 = (uint32_t)mz_crc32(MZ_CRC32_INIT, output, inflated);
    *bytes_written = (uint32_t)inflated;
    return ESP_OK;
}
#endif

static esp_err_t zip_inflate_file(FILE *archive,
                                  FILE *output,
                                  const zip_reader_entry_t *entry,
                                  uint8_t *input,
                                  uint8_t *dict,
                                  uint32_t *crc32,
                                  uint32_t *bytes_written,
                                  const solar_os_unzip_options_t *options)
{
#ifdef CONFIG_IDF_TARGET_ESP32
    /* The original ESP32 ROM inflater corrupts resumed raw-deflate output
     * after its input buffer is refilled.  Keep the bounded streaming path
     * for small entries, and use the ROM one-shot helper for larger entries. */
    if (entry->compressed_size > ZIP_IO_BUFFER_SIZE) {
        const size_t output_size = entry->uncompressed_size > 0U ?
            entry->uncompressed_size : 1U;
        uint8_t *inflated = zip_malloc(output_size);
        if (inflated == NULL) {
            return ESP_ERR_NO_MEM;
        }
        esp_err_t ret = zip_inflate_full_input(archive,
                                               entry,
                                               inflated,
                                               crc32,
                                               bytes_written);
        size_t offset = 0U;
        while (ret == ESP_OK && offset < *bytes_written) {
            if (zip_cancelled(options)) {
                ret = ESP_ERR_TIMEOUT;
                break;
            }
            const size_t remaining = *bytes_written - offset;
            const size_t chunk = remaining > ZIP_IO_BUFFER_SIZE ?
                ZIP_IO_BUFFER_SIZE : remaining;
            if (!zip_write_all(output, &inflated[offset], chunk)) {
                ret = ESP_FAIL;
                break;
            }
            offset += chunk;
            zip_yield();
        }
        solar_os_memory_free(inflated);
        return ret;
    }
#endif

    tinfl_decompressor *decompressor = zip_calloc(1, sizeof(*decompressor));
    if (decompressor == NULL) {
        return ESP_ERR_NO_MEM;
    }
    tinfl_init(decompressor);

    uint32_t compressed_left = entry->compressed_size;
    size_t input_pos = 0;
    size_t input_len = 0;
    size_t dict_pos = 0;
    tinfl_status status = TINFL_STATUS_NEEDS_MORE_INPUT;
    *crc32 = MZ_CRC32_INIT;
    *bytes_written = 0;

    while (status != TINFL_STATUS_DONE) {
        if (zip_cancelled(options)) {
            solar_os_memory_free(decompressor);
            return ESP_ERR_TIMEOUT;
        }
        if (input_pos == input_len && compressed_left > 0) {
            const size_t request = compressed_left > ZIP_IO_BUFFER_SIZE ?
                ZIP_IO_BUFFER_SIZE :
                compressed_left;
            input_len = fread(input, 1, request, archive);
            if (input_len != request) {
                solar_os_memory_free(decompressor);
                return ESP_FAIL;
            }
            input_pos = 0;
            compressed_left -= (uint32_t)input_len;
        }

        size_t in_bytes = input_len - input_pos;
        size_t out_bytes = ZIP_INFLATE_DICT_SIZE - dict_pos;
        const uint32_t flags = compressed_left > 0 ? TINFL_FLAG_HAS_MORE_INPUT : 0;
        status = tinfl_decompress(decompressor,
                                  &input[input_pos],
                                  &in_bytes,
                                  dict,
                                  &dict[dict_pos],
                                  &out_bytes,
                                  flags);
        input_pos += in_bytes;

        if (out_bytes > 0) {
            if (*bytes_written > entry->uncompressed_size || out_bytes > entry->uncompressed_size - *bytes_written) {
                solar_os_memory_free(decompressor);
                return ESP_ERR_INVALID_SIZE;
            }
            if (!zip_write_all(output, &dict[dict_pos], out_bytes)) {
                solar_os_memory_free(decompressor);
                return ESP_FAIL;
            }
            *crc32 = (uint32_t)mz_crc32(*crc32, &dict[dict_pos], out_bytes);
            *bytes_written += (uint32_t)out_bytes;
            dict_pos = (dict_pos + out_bytes) & (ZIP_INFLATE_DICT_SIZE - 1U);
        }

        if (status < TINFL_STATUS_DONE) {
            solar_os_memory_free(decompressor);
            return ESP_FAIL;
        }
        if (status == TINFL_STATUS_NEEDS_MORE_INPUT &&
            input_pos == input_len &&
            compressed_left == 0) {
            solar_os_memory_free(decompressor);
            return ESP_FAIL;
        }
        zip_yield();
    }

    solar_os_memory_free(decompressor);
    return ESP_OK;
}

static esp_err_t zip_reader_find_entry(zip_reader_t *reader,
                                       const char *entry_name,
                                       zip_reader_entry_t *out_entry)
{
    if (reader == NULL || reader->file == NULL || entry_name == NULL || out_entry == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (fseek(reader->file, reader->central_offset, SEEK_SET) != 0) {
        return ESP_FAIL;
    }

    for (uint16_t i = 0; i < reader->entry_count; i++) {
        zip_reader_entry_t entry;
        esp_err_t ret = zip_reader_read_central_entry(reader->file, &entry);
        if (ret != ESP_OK) {
            return ret;
        }
        if (!entry.directory && strcmp(entry.name, entry_name) == 0) {
            *out_entry = entry;
            return ESP_OK;
        }
        zip_yield();
    }
    return ESP_ERR_NOT_FOUND;
}

static esp_err_t zip_copy_stored_memory(FILE *archive,
                                        const zip_reader_entry_t *entry,
                                        uint8_t *output,
                                        uint32_t *crc32)
{
    uint32_t remaining = entry->uncompressed_size;
    uint32_t offset = 0;
    *crc32 = MZ_CRC32_INIT;

    while (remaining > 0) {
        const size_t request = remaining > ZIP_IO_BUFFER_SIZE ? ZIP_IO_BUFFER_SIZE : remaining;
        const size_t bytes_read = fread(&output[offset], 1, request, archive);
        if (bytes_read != request) {
            return ESP_FAIL;
        }
        *crc32 = (uint32_t)mz_crc32(*crc32, &output[offset], bytes_read);
        offset += (uint32_t)bytes_read;
        remaining -= (uint32_t)bytes_read;
        zip_yield();
    }
    return ESP_OK;
}

static esp_err_t zip_inflate_memory(FILE *archive,
                                    const zip_reader_entry_t *entry,
                                    uint8_t *output,
                                    uint8_t *input,
                                    uint8_t *dict,
                                    uint32_t *crc32,
                                    uint32_t *bytes_written)
{
#ifdef CONFIG_IDF_TARGET_ESP32
    if (entry->compressed_size > ZIP_IO_BUFFER_SIZE) {
        return zip_inflate_full_input(archive,
                                      entry,
                                      output,
                                      crc32,
                                      bytes_written);
    }
#endif

    tinfl_decompressor *decompressor = zip_calloc(1, sizeof(*decompressor));
    if (decompressor == NULL) {
        return ESP_ERR_NO_MEM;
    }
    tinfl_init(decompressor);

    uint32_t compressed_left = entry->compressed_size;
    size_t input_pos = 0;
    size_t input_len = 0;
    size_t dict_pos = 0;
    tinfl_status status = TINFL_STATUS_NEEDS_MORE_INPUT;
    *crc32 = MZ_CRC32_INIT;
    *bytes_written = 0;

    while (status != TINFL_STATUS_DONE) {
        if (input_pos == input_len && compressed_left > 0) {
            const size_t request = compressed_left > ZIP_IO_BUFFER_SIZE ?
                ZIP_IO_BUFFER_SIZE :
                compressed_left;
            input_len = fread(input, 1, request, archive);
            if (input_len != request) {
                solar_os_memory_free(decompressor);
                return ESP_FAIL;
            }
            input_pos = 0;
            compressed_left -= (uint32_t)input_len;
        }

        size_t in_bytes = input_len - input_pos;
        size_t out_bytes = ZIP_INFLATE_DICT_SIZE - dict_pos;
        const uint32_t flags = compressed_left > 0 ? TINFL_FLAG_HAS_MORE_INPUT : 0;
        status = tinfl_decompress(decompressor,
                                  &input[input_pos],
                                  &in_bytes,
                                  dict,
                                  &dict[dict_pos],
                                  &out_bytes,
                                  flags);
        input_pos += in_bytes;

        if (out_bytes > 0) {
            if (*bytes_written > entry->uncompressed_size ||
                out_bytes > entry->uncompressed_size - *bytes_written) {
                solar_os_memory_free(decompressor);
                return ESP_ERR_INVALID_SIZE;
            }
            memcpy(&output[*bytes_written], &dict[dict_pos], out_bytes);
            *crc32 = (uint32_t)mz_crc32(*crc32, &dict[dict_pos], out_bytes);
            *bytes_written += (uint32_t)out_bytes;
            dict_pos = (dict_pos + out_bytes) & (ZIP_INFLATE_DICT_SIZE - 1U);
        }

        if (status < TINFL_STATUS_DONE) {
            solar_os_memory_free(decompressor);
            return ESP_FAIL;
        }
        if (status == TINFL_STATUS_NEEDS_MORE_INPUT &&
            input_pos == input_len &&
            compressed_left == 0) {
            solar_os_memory_free(decompressor);
            return ESP_FAIL;
        }
        zip_yield();
    }

    solar_os_memory_free(decompressor);
    return ESP_OK;
}

static esp_err_t zip_extract_entry(zip_reader_t *reader,
                                   const zip_reader_entry_t *entry,
                                   const char *dest_dir,
                                   const solar_os_unzip_options_t *options,
                                   uint8_t *input,
                                   uint8_t *dict)
{
    char out_path[SOLAR_OS_STORAGE_LONG_PATH_MAX + 1U];
    if (!solar_os_storage_join_child(out_path, sizeof(out_path), dest_dir, entry->name)) {
        return ESP_ERR_INVALID_SIZE;
    }
    size_t length = strlen(out_path);
    if (entry->directory && length > 0 && out_path[length - 1U] == '/') out_path[--length] = '\0';
    if (length >= SOLAR_OS_STORAGE_LONG_PATH_MAX) return ESP_ERR_INVALID_SIZE;

    if (!strcmp(out_path, reader->archive_path)) return ESP_ERR_INVALID_ARG;
    if (options && options->entry_start) {
        options->entry_start(entry->name, options->user);
    }
    if (entry->directory) {
        const esp_err_t ret = zip_mkdir_p(out_path);
        if (ret == ESP_OK) {
            zip_report_read(options,
                            SOLAR_OS_ZIP_EVENT_DIRECTORY,
                            entry->name,
                            out_path,
                            entry->method,
                            entry->compressed_size,
                            entry->uncompressed_size);
        }
        return ret;
    }

    esp_err_t ret = zip_mkdir_parent(out_path);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = zip_skip_local_header(reader->file, entry);
    if (ret != ESP_OK) {
        return ret;
    }

    zip_stage_t stage;
    FILE *output;
    ret = zip_stage_open(out_path, &stage, &output);
    if (ret != ESP_OK) return ret;

    uint32_t crc32 = 0;
    uint32_t bytes_written = 0;
    ret = entry->method == ZIP_METHOD_STORE ?
        zip_copy_stored(reader->file, output, entry, input, &crc32, &bytes_written, options) :
        zip_inflate_file(reader->file, output, entry, input, dict, &crc32, &bytes_written, options);

    if (ret == ESP_OK && (crc32 != entry->crc32 || bytes_written != entry->uncompressed_size))
        ret = ESP_ERR_INVALID_CRC;
    if (ret == ESP_OK && zip_cancelled(options)) ret = ESP_ERR_TIMEOUT;
    ret = zip_stage_finish(output, &stage, out_path, ret);
    if (ret != ESP_OK) return ret;

    zip_report_read(options,
                    SOLAR_OS_ZIP_EVENT_EXTRACT,
                    entry->name,
                    out_path,
                    entry->method,
                    entry->compressed_size,
                    entry->uncompressed_size);
    return ESP_OK;
}

static esp_err_t zip_create(const char *archive_path,
                              const char * const *source_paths,
                              size_t source_count,
                              const solar_os_zip_options_t *options)
{
    if (archive_path == NULL || archive_path[0] == '\0' ||
        source_paths == NULL || source_count == 0) {
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }

    char archive[SOLAR_OS_STORAGE_LONG_PATH_MAX];
    const esp_err_t normalized = solar_os_storage_normalize_path(archive_path, archive, sizeof(archive));
    if (normalized != ESP_OK) return normalized;

    zip_stage_t stage;
    zip_writer_t writer = {
        .archive_path = archive,
        .stage_directory = stage.directory,
        .options = options,
    };
    writer.in_buffer = zip_malloc(ZIP_IO_BUFFER_SIZE);
    writer.out_buffer = zip_malloc(TDEFL_OUT_BUF_SIZE);
    if (writer.in_buffer == NULL || writer.out_buffer == NULL) {
        solar_os_memory_free(writer.in_buffer);
        solar_os_memory_free(writer.out_buffer);
        return ESP_ERR_NO_MEM;
    }

    esp_err_t ret = zip_mkdir_parent(archive);
    if (ret == ESP_OK) ret = zip_stage_open(archive, &stage, &writer.file);

    for (size_t i = 0; ret == ESP_OK && i < source_count; i++) {
        if (source_paths[i] == NULL || source_paths[i][0] == '\0') {
            ret = ESP_ERR_INVALID_ARG;
            break;
        }

        char source[SOLAR_OS_STORAGE_LONG_PATH_MAX];
        ret = solar_os_storage_normalize_path(source_paths[i], source, sizeof(source));
        if (ret != ESP_OK) break;
        const char *base = zip_path_basename(source);
        if (base[0] == '\0') {
            ret = ESP_ERR_INVALID_ARG;
            break;
        }
        ret = zip_add_path(&writer, source, base);
    }

    if (ret == ESP_OK) {
        ret = zip_writer_finish(&writer);
    }

    if (writer.file) ret = zip_stage_finish(writer.file, &stage, archive, ret);
    for (size_t i = 0; i < writer.entry_count; i++) solar_os_memory_free((void *)writer.entries[i].name);
    solar_os_memory_free(writer.entries);
    solar_os_memory_free(writer.in_buffer);
    solar_os_memory_free(writer.out_buffer);
    return ret;
}

esp_err_t solar_os_zip_create(const char *archive_path,
                              const char *const *source_paths,
                              size_t source_count,
                              const solar_os_zip_options_t *options)
{
    if (atomic_flag_test_and_set(&zip_writing)) return ESP_ERR_INVALID_STATE;
    const esp_err_t result = zip_create(archive_path, source_paths, source_count, options);
    atomic_flag_clear(&zip_writing);
    return result;
}

esp_err_t solar_os_zip_list(const char *archive_path,
                            solar_os_zip_progress_cb_t progress,
                            void *user)
{
    if (archive_path == NULL || archive_path[0] == '\0') {
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }

    zip_reader_t reader;
    esp_err_t ret = zip_reader_open(&reader, archive_path);
    if (ret != ESP_OK) {
        return ret;
    }

    if (fseek(reader.file, reader.central_offset, SEEK_SET) != 0) {
        zip_reader_close(&reader);
        return ESP_FAIL;
    }

    for (uint16_t i = 0; i < reader.entry_count; i++) {
        zip_reader_entry_t entry;
        ret = zip_reader_read_central_entry(reader.file, &entry);
        if (ret != ESP_OK) {
            break;
        }
        if (progress) {
            solar_os_zip_event_info_t info = {.event = SOLAR_OS_ZIP_EVENT_LIST,
                .archive_name = entry.name, .method = entry.method, .flags = entry.flags,
                .external_attributes = entry.external_attributes,
                .compressed_size = entry.compressed_size, .uncompressed_size = entry.uncompressed_size};
            progress(&info, user);
        }
        zip_yield();
    }

    zip_reader_close(&reader);
    return ret;
}

static esp_err_t zip_extract(const char *archive_path,
                               const char *dest_dir,
                               const solar_os_unzip_options_t *options)
{
    if (archive_path == NULL || archive_path[0] == '\0' ||
        dest_dir == NULL || dest_dir[0] == '\0') {
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }

    char archive[SOLAR_OS_STORAGE_LONG_PATH_MAX], destination[SOLAR_OS_STORAGE_LONG_PATH_MAX];
    esp_err_t ret = solar_os_storage_normalize_path(archive_path, archive, sizeof(archive));
    if (ret == ESP_OK) ret = solar_os_storage_normalize_path(dest_dir, destination, sizeof(destination));
    if (ret != ESP_OK) return ret;

    ret = zip_mkdir_p(destination);
    if (ret != ESP_OK) {
        return ret;
    }

    zip_reader_t reader;
    ret = zip_reader_open(&reader, archive);
    if (ret != ESP_OK) {
        return ret;
    }

    uint8_t *input = zip_malloc(ZIP_IO_BUFFER_SIZE);
    uint8_t *dict = zip_malloc(ZIP_INFLATE_DICT_SIZE);
    if (input == NULL || dict == NULL) {
        solar_os_memory_free(input);
        solar_os_memory_free(dict);
        zip_reader_close(&reader);
        return ESP_ERR_NO_MEM;
    }

    if (fseek(reader.file, reader.central_offset, SEEK_SET) != 0) {
        ret = ESP_FAIL;
    }

    for (uint16_t i = 0; ret == ESP_OK && i < reader.entry_count; i++) {
        if (zip_cancelled(options)) { ret = ESP_ERR_TIMEOUT; break; }
        const long next_central = ftell(reader.file);
        zip_reader_entry_t entry;
        ret = zip_reader_read_central_entry(reader.file, &entry);
        const long after_central = ftell(reader.file);
        if (ret != ESP_OK) {
            break;
        }
        ret = zip_extract_entry(&reader, &entry, destination, options, input, dict);
        if (ret != ESP_OK) {
            break;
        }
        if (next_central < 0 || after_central < 0 || fseek(reader.file, after_central, SEEK_SET) != 0) {
            ret = ESP_FAIL;
            break;
        }
        zip_yield();
    }

    solar_os_memory_free(input);
    solar_os_memory_free(dict);
    zip_reader_close(&reader);
    return ret;
}

esp_err_t solar_os_zip_extract(const char *archive_path, const char *dest_dir,
                               const solar_os_unzip_options_t *options)
{
    if (atomic_flag_test_and_set(&zip_writing)) return ESP_ERR_INVALID_STATE;
    const esp_err_t result = zip_extract(archive_path, dest_dir, options);
    atomic_flag_clear(&zip_writing);
    return result;
}

static esp_err_t zip_open_entry(const char *path, const char *name,
                                zip_reader_t *reader, zip_reader_entry_t *entry)
{
    if (!path || !*path || !zip_name_is_safe(name)) return ESP_ERR_INVALID_ARG;
    esp_err_t err = zip_reader_open(reader, path);
    if (err != ESP_OK) return err;
    err = zip_reader_find_entry(reader, name, entry);
    if (err == ESP_OK) err = zip_skip_local_header(reader->file, entry);
    if (err != ESP_OK) zip_reader_close(reader);
    return err;
}

static esp_err_t zip_read_entry(zip_reader_t *reader, const zip_reader_entry_t *entry,
                                 uint8_t *data)
{
    uint32_t crc32 = 0;
    uint32_t bytes_written = entry->uncompressed_size;
    esp_err_t err;
    if (entry->method == ZIP_METHOD_STORE) {
        if (entry->compressed_size != entry->uncompressed_size) return ESP_ERR_INVALID_SIZE;
        err = zip_copy_stored_memory(reader->file, entry, data, &crc32);
    } else {
        uint8_t *input = zip_malloc(ZIP_IO_BUFFER_SIZE);
        uint8_t *dict = zip_malloc(ZIP_INFLATE_DICT_SIZE);
        err = input && dict ?
            zip_inflate_memory(reader->file, entry, data, input, dict, &crc32, &bytes_written) :
            ESP_ERR_NO_MEM;
        solar_os_memory_free(input);
        solar_os_memory_free(dict);
    }
    if (err != ESP_OK) return err;
    return crc32 == entry->crc32 && bytes_written == entry->uncompressed_size ?
        ESP_OK : ESP_ERR_INVALID_CRC;
}

esp_err_t solar_os_zip_read_into(const char *archive_path, const char *entry_name,
                                 void *data, size_t capacity, size_t *out_len)
{
    if (!out_len || (!data && capacity)) return ESP_ERR_INVALID_ARG;
    *out_len = 0;
    zip_reader_t reader;
    zip_reader_entry_t entry;
    esp_err_t err = zip_open_entry(archive_path, entry_name, &reader, &entry);
    if (err != ESP_OK) return err;

    if (entry.uncompressed_size > capacity) {
        *out_len = entry.uncompressed_size;
        err = ESP_ERR_INVALID_SIZE;
    } else {
        uint8_t empty = 0;
        err = zip_read_entry(&reader, &entry, data ? data : &empty);
        if (err == ESP_OK) *out_len = entry.uncompressed_size;
    }
    zip_reader_close(&reader);
    return err;
}

esp_err_t solar_os_zip_read_file(const char *archive_path,
                                  const char *entry_name,
                                  size_t max_len,
                                  uint8_t **out_data,
                                  size_t *out_len)
{
    if (!out_data || !out_len) return ESP_ERR_INVALID_ARG;
    *out_data = NULL;
    *out_len = 0;
    zip_reader_t reader;
    zip_reader_entry_t entry;
    esp_err_t err = zip_open_entry(archive_path, entry_name, &reader, &entry);
    if (err != ESP_OK) return err;
    const size_t size = entry.uncompressed_size;
    if (!size || size == SIZE_MAX || (max_len && size > max_len)) {
        zip_reader_close(&reader);
        return ESP_ERR_INVALID_SIZE;
    }
    uint8_t *data = zip_malloc(size + 1U);
    err = data ? zip_read_entry(&reader, &entry, data) : ESP_ERR_NO_MEM;
    zip_reader_close(&reader);
    if (err != ESP_OK) {
        solar_os_memory_free(data);
        return err;
    }
    data[size] = '\0';
    *out_data = data;
    *out_len = size;
    return ESP_OK;
}

void solar_os_zip_free(uint8_t *data)
{
    solar_os_memory_free(data);
}
