#include "storage.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { PATH_CAPACITY = 2048 };
const char *MugenPs5_AssetRoot = MUGEN_PS5_APP_ROOT "/mugen";
const char *MugenPs5_SettingsRoot = MUGEN_PS5_SANDBOX_STATE;

static int in_tree(const char *path, const char *root)
{
    size_t length = strlen(root);
    return strncmp(path, root, length) == 0 &&
           (path[length] == '/' || path[length] == '\0');
}

static const char *resolve_path(const char *path, char buffer[PATH_CAPACITY], int write)
{
    char normalized[PATH_CAPACITY];
    size_t length = strlen(path);
    const char *root = MugenPs5_AssetRoot;
    const char *part;

    if (length >= sizeof(normalized)) {
        errno = ENAMETOOLONG;
        return NULL;
    }
    for (size_t i = 0; i <= length; ++i) {
        normalized[i] = path[i] == '\\' ? '/' : path[i];
    }
    if (normalized[0] == '/') {
        /* The shared install can be writable even when /app0 is read-only. */
        if (write && (in_tree(normalized, MUGEN_PS5_INSTALL_ROOT) ||
                      in_tree(normalized, MUGEN_PS5_APP_ROOT) ||
                      in_tree(normalized, MUGEN_PS5_EXTERNAL_GAME))) {
            errno = EROFS;
            return NULL;
        }
        if (strcmp(normalized, path) == 0) {
            return path;
        }
        memcpy(buffer, normalized, length + 1);
        return buffer;
    }
    part = normalized;
    while (part[0] == '.' && part[1] == '/') {
        part += 2;
    }
    for (const char *segment = part; *segment != '\0';) {
        const char *end = strchr(segment, '/');
        size_t count = end == NULL ? strlen(segment) : (size_t)(end - segment);
        if (count == 2 && segment[0] == '.' && segment[1] == '.') {
            errno = EACCES;
            return NULL;
        }
        if (end == NULL) {
            break;
        }
        segment = end + 1;
    }
    if (strcmp(part, "mugen.log") == 0) {
        root = "/download0";
    } else if (write || strcmp(part, "data/mugen.cfg") == 0 ||
               strcmp(part, "data/mugen.ps5.cfg") == 0) {
        root = MugenPs5_SettingsRoot;
    }
    if (snprintf(buffer, PATH_CAPACITY, "%s/%s", root, part) >= PATH_CAPACITY) {
        errno = ENAMETOOLONG;
        return NULL;
    }
    return buffer;
}

FILE *__real_fopen(const char *, const char *);
FILE *__wrap_fopen(const char *path, const char *mode)
{
    char buffer[PATH_CAPACITY];
    path = resolve_path(path, buffer, strpbrk(mode, "wa+") != NULL);
    return path == NULL ? NULL : __real_fopen(path, mode);
}

int __real_open(const char *, int, ...);
int __wrap_open(const char *path, int flags, ...)
{
    char buffer[PATH_CAPACITY];
    path = resolve_path(path, buffer, (flags & (O_WRONLY | O_RDWR | O_CREAT | O_TRUNC | O_APPEND)) != 0);
    if (path == NULL) {
        return -1;
    }
    if ((flags & O_CREAT) != 0) {
        va_list args;
        va_start(args, flags);
        int mode = va_arg(args, int);
        va_end(args);
        return __real_open(path, flags, mode);
    }
    return __real_open(path, flags);
}

int __real_stat(const char *, struct stat *);
int __wrap_stat(const char *path, struct stat *info)
{
    char buffer[PATH_CAPACITY];
    path = resolve_path(path, buffer, 0);
    return path == NULL ? -1 : __real_stat(path, info);
}

int __real_access(const char *, int);
int __wrap_access(const char *path, int mode)
{
    char buffer[PATH_CAPACITY];
    path = resolve_path(path, buffer, (mode & W_OK) != 0);
    return path == NULL ? -1 : __real_access(path, mode);
}

DIR *__real_opendir(const char *);
DIR *__wrap_opendir(const char *path)
{
    char buffer[PATH_CAPACITY];
    path = resolve_path(path, buffer, 0);
    return path == NULL ? NULL : __real_opendir(path);
}

int __real_unlink(const char *);
int __wrap_unlink(const char *path)
{
    char buffer[PATH_CAPACITY];
    path = resolve_path(path, buffer, 1);
    return path == NULL ? -1 : __real_unlink(path);
}

int __real_remove(const char *);
int __wrap_remove(const char *path)
{
    char buffer[PATH_CAPACITY];
    path = resolve_path(path, buffer, 1);
    return path == NULL ? -1 : __real_remove(path);
}

int __real_rename(const char *, const char *);
int __wrap_rename(const char *from, const char *to)
{
    char from_buffer[PATH_CAPACITY], to_buffer[PATH_CAPACITY];
    from = resolve_path(from, from_buffer, 1);
    to = resolve_path(to, to_buffer, 1);
    return from == NULL || to == NULL ? -1 : __real_rename(from, to);
}

int __real_mkdir(const char *, mode_t);
int __wrap_mkdir(const char *path, mode_t mode)
{
    char buffer[PATH_CAPACITY];
    path = resolve_path(path, buffer, 1);
    return path == NULL ? -1 : __real_mkdir(path, mode);
}
