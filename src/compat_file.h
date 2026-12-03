#ifndef MUGEN_COMPAT_FILE_H
#define MUGEN_COMPAT_FILE_H

#include <errno.h>
#include <stdio.h>
#include <string.h>

/*
 * Port addition: packs use backslashes as directory separators. Preserve
 * that convention on POSIX, and keep this helper independent of file.c so
 * standalone Stream/renderer harnesses can link without the asset loaders.
 */
static inline const char *Compat_FopenPath(const char *path, char *buf, size_t cap)
{
#ifndef _WIN32
    size_t i;

    if (strchr(path, '\\') != NULL) {
        size_t len = strlen(path);
        if (len >= cap) {
            return NULL;
        }
        for (i = 0; i < len; i++) {
            buf[i] = (path[i] == '\\') ? '/' : path[i];
        }
        buf[i] = '\0';
        return buf;
    }
#else
    (void)buf;
    (void)cap;
#endif
    return path;
}

static inline FILE *Compat_Fopen(const char *path, const char *mode)
{
    char buf[0x800];
    const char *open_path = Compat_FopenPath(path, buf, sizeof(buf));

    if (open_path == NULL) {
        errno = ENAMETOOLONG;
        return NULL;
    }
    return fopen(open_path, mode);
}

#endif
