#ifndef MUGEN_COMPAT_FILE_H
#define MUGEN_COMPAT_FILE_H

#include <stdio.h>
#include <string.h>

/* Port addition: packs use backslashes as directory separators. Preserve
 * that convention on POSIX, and keep this helper independent of file.c so
 * standalone Stream/renderer harnesses can link without the asset loaders. */
static inline FILE *Compat_Fopen(const char *path, const char *mode)
{
#ifndef _WIN32
    char buf[0x800];
    size_t i;

    if (strchr(path, '\\') != NULL && strlen(path) < sizeof(buf)) {
        for (i = 0; path[i] != '\0'; i++) {
            buf[i] = (path[i] == '\\') ? '/' : path[i];
        }
        buf[i] = '\0';
        return fopen(buf, mode);
    }
#endif
    return fopen(path, mode);
}

#endif
