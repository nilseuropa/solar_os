/* Short paths use the existing buffers. Grow a scratch buffer only if a call
 * needs it. The VFS context lock protects both the buffers and their pointers. */
static bool solar_os_fat_path(const char *drive, const char **path, char *small,
                              size_t small_size, char **large, size_t *large_size)
{
    const size_t drive_len = strlen(drive);
    const size_t path_len = strlen(*path);
    if (path_len > 4096) {
        errno = ENAMETOOLONG;
        return false;
    }
    const size_t need = drive_len + path_len + 1;
    char *dest = small;
    if (need > small_size) {
        if (need > *large_size) {
            char *resized = realloc(*large, need);
            if (!resized) {
                errno = ENOMEM;
                return false;
            }
            *large = resized;
            *large_size = need;
        }
        dest = *large;
    }
    memcpy(dest, drive, drive_len);
    memcpy(dest + drive_len, *path, path_len + 1);
    *path = dest;
    return true;
}

static bool prepend_drive_to_path(vfs_fat_ctx_t *ctx, const char **path, const char **path2)
{
    return solar_os_fat_path(ctx->fat_drive, path, ctx->tmp_path_buf, sizeof(ctx->tmp_path_buf),
                             &ctx->long_path, &ctx->long_path_size) &&
        (!path2 || solar_os_fat_path(ctx->fat_drive, path2, ctx->tmp_path_buf2,
                                      sizeof(ctx->tmp_path_buf2), &ctx->long_path2, &ctx->long_path_size2));
}
