#include "solar_os_storage.h"

#include <errno.h>
#include <string.h>

#include "solar_os_memory.h"

typedef struct storage_walk_frame {
    struct storage_walk_frame *parent;
    DIR *dir;
    size_t path_len;
    size_t target_len;
} storage_walk_frame_t;

esp_err_t solar_os_storage_walk_tree(const char *root, const char *target,
    solar_os_storage_walk_fn visit, solar_os_storage_cancel_fn cancel, void *user)
{
    if (root == NULL || !*root || (target != NULL && !*target) || visit == NULL) {
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }
    const size_t path_size = SOLAR_OS_STORAGE_LONG_PATH_MAX;
    if (strlen(root) >= path_size || (target != NULL && strlen(target) >= path_size)) {
        errno = ENAMETOOLONG;
        return ESP_ERR_INVALID_SIZE;
    }
    char *path = solar_os_memory_alloc(path_size * (target != NULL ? 2U : 1U) +
        SOLAR_OS_STORAGE_FILENAME_UTF8_MAX, SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "storage.walk.paths");
    if (path == NULL) {
        errno = ENOMEM;
        return ESP_ERR_NO_MEM;
    }
    char *destination = target != NULL ? path + path_size : NULL;
    char *name = destination != NULL ? destination + path_size : path + path_size;
    strcpy(path, root);
    if (destination != NULL) strcpy(destination, target);

    storage_walk_frame_t *top = NULL;
    esp_err_t result = ESP_OK;
    bool enter = true;
    while (result == ESP_OK && (enter || top != NULL)) {
        if (cancel != NULL && cancel(user)) {
            errno = ECANCELED;
            result = ESP_ERR_INVALID_STATE;
            break;
        }
        errno = 0;
        if (enter) {
            enter = false;
            struct stat info;
            if (stat(path, &info) != 0) {
                result = ESP_FAIL;
                break;
            }
            if (!S_ISDIR(info.st_mode)) {
                result = visit(SOLAR_OS_STORAGE_WALK_FILE, path, destination, &info, user);
                continue;
            }
            storage_walk_frame_t *frame = solar_os_memory_alloc(sizeof(*frame),
                SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "storage.walk.directory");
            if (frame == NULL) {
                errno = ENOMEM;
                result = ESP_ERR_NO_MEM;
                break;
            }
            DIR *dir = opendir(path);
            if (dir == NULL) {
                const int error = errno;
                solar_os_memory_free(frame);
                errno = error;
                result = ESP_FAIL;
                break;
            }
            *frame = (storage_walk_frame_t){top, dir, strlen(path),
                destination != NULL ? strlen(destination) : 0U};
            top = frame;
            result = visit(SOLAR_OS_STORAGE_WALK_ENTER, path, destination, &info, user);
            continue;
        }

        path[top->path_len] = '\0';
        if (destination != NULL) destination[top->target_len] = '\0';
        const int status = solar_os_storage_read_dir(top->dir, name, SOLAR_OS_STORAGE_FILENAME_UTF8_MAX, NULL);
        if (status < 0) {
            result = ESP_FAIL;
        } else if (status == 0) {
            result = closedir(top->dir) == 0 ? ESP_OK : ESP_FAIL;
            const int error = errno;
            storage_walk_frame_t *finished = top;
            top = top->parent;
            solar_os_memory_free(finished);
            errno = error;
            if (result == ESP_OK) result = visit(SOLAR_OS_STORAGE_WALK_LEAVE, path, destination, NULL, user);
        } else if (strcmp(name, ".") != 0 && strcmp(name, "..") != 0) {
            if (!solar_os_storage_join_child(path, path_size, path, name) ||
                (destination != NULL && !solar_os_storage_join_child(destination, path_size, destination, name))) {
                errno = ENAMETOOLONG;
                result = ESP_ERR_INVALID_SIZE;
            } else {
                enter = true;
            }
        }
    }
    const int error = errno != 0 ? errno : EIO;
    while (top != NULL) {
        closedir(top->dir);
        storage_walk_frame_t *finished = top;
        top = top->parent;
        solar_os_memory_free(finished);
    }
    solar_os_memory_free(path);
    if (result != ESP_OK) errno = error;
    return result;
}
