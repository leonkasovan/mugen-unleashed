/*
 * Asset I/O: one read-only view over the game tree and, when the build has it,
 * an explicitly mounted ZIP pack (port addition; docs/FILE_IO_PLAN.md).
 *
 * Original module: none. Every function in this file is new. It exists so the
 * reconstructed loaders keep their own lookup rules (src/file.c) while the
 * backend that answers a lookup can be a loose file or an archive entry; the
 * engine's config, saves and logs never come through here.
 */
#include "mugen.h"

#ifdef MUGEN_PHYSFS
#include "physfs.h"
#endif

#define ASSETIO_PATH_MAX 0x400

/* One open asset. Native handles keep the FILE * the caller would have had;
 * packed ones keep the backend handle in `handle` and are binary underneath. */
struct AssetFile {
    int packed;
    int eof;
    int error;
    FILE *fp;
    void *handle;
};

static char g_packPath[ASSETIO_PATH_MAX];
static char g_error[ASSETIO_PATH_MAX + 0x40];
static int g_packMounted;
#ifdef MUGEN_PHYSFS
static int g_physfsStarted;
#endif

void AssetIO_SetPackPath(const char *path)
{
    g_packPath[0] = '\0';
    if (path != NULL) {
        strncat(g_packPath, path, sizeof(g_packPath) - 1);
    }
}

const char *AssetIO_PackPath(void)
{
    return g_packPath;
}

const char *AssetIO_Error(void)
{
    return g_error;
}

int AssetIO_PackActive(void)
{
    return g_packMounted;
}

/*
 * Translates an engine asset path into the platform-independent notation the
 * backend uses: '/' separators, no leading "./", relative to the pack root.
 *
 * Anything that names an operating-system location rather than a place inside
 * the pack is refused -- rooted paths, drive letters, UNC shares, device paths
 * (Vita's "ux0:", and the original's "file.zip:entry" zip syntax), and any
 * path with a "." or ".." component. The legacy resolvers never hand the pack
 * one of those, and refusing them here keeps a traversal attempt inside a
 * pack from becoming a read outside it.
 */
static int AssetIO_VirtualPath(const char *path, char *out, size_t capacity)
{
    const char *p;
    size_t n = 0;

    if (path == NULL || path[0] == '\0') {
        return 0;
    }
    if (path[0] == '/' || path[0] == '\\' || strchr(path, ':') != NULL) {
        return 0;
    }
    while (path[0] == '.' && (path[1] == '/' || path[1] == '\\')) {
        path += 2;
    }
    for (p = path; *p != '\0'; p++) {
        if (n + 1 >= capacity) {
            return 0;
        }
        out[n++] = (*p == '\\') ? '/' : *p;
    }
    out[n] = '\0';
    if (n == 0) {
        return 0;
    }
    for (p = out; *p != '\0';) {
        const char *slash = strchr(p, '/');
        size_t len = (slash != NULL) ? (size_t)(slash - p) : strlen(p);

        if (len == 0 ||
            (len == 1 && p[0] == '.') ||
            (len == 2 && p[0] == '.' && p[1] == '.')) {
            return 0;
        }
        if (slash == NULL) {
            break;
        }
        p = slash + 1;
    }
    return 1;
}

int AssetIO_Startup(void)
{
    g_error[0] = '\0';
    if (g_packPath[0] == '\0') {
        g_packMounted = 0;
        return 1;
    }
    if (g_packMounted) {
        /* Already mounted: the engine restarts its session without tearing the
         * layer down on some paths, and a second mount would stack the same
         * archive on the search path twice. */
        return 1;
    }
#ifdef MUGEN_PHYSFS
    /*
     * argv0 is only used for the library's own "base directory" queries, which
     * this layer never asks for: every path here is relative to the pack or a
     * loose file the caller spelled out. A name is still required.
     */
    if (!g_physfsStarted) {
        if (!PHYSFS_init("mugen-unleashed")) {
            snprintf(g_error, sizeof(g_error), "PhysicsFS init failed: %s",
                     PHYSFS_getErrorByCode(PHYSFS_getLastErrorCode()));
            return 0;
        }
        g_physfsStarted = 1;
        /* The default, set explicitly: a pack entry must not name a symlink
         * that leads out of the pack. */
        PHYSFS_permitSymbolicLinks(0);
    }
    if (!PHYSFS_mount(g_packPath, NULL, 1)) {
        snprintf(g_error, sizeof(g_error), "%s: %s", g_packPath,
                 PHYSFS_getErrorByCode(PHYSFS_getLastErrorCode()));
        return 0;
    }
    g_packMounted = 1;
    return 1;
#else
    snprintf(g_error, sizeof(g_error),
             "%s: this build has no asset pack support (build with MUGEN_PHYSFS=1)",
             g_packPath);
    return 0;
#endif
}

void AssetIO_Shutdown(void)
{
#ifdef MUGEN_PHYSFS
    if (g_packMounted) {
        PHYSFS_unmount(g_packPath);
        g_packMounted = 0;
    }
    if (g_physfsStarted) {
        PHYSFS_deinit();
        g_physfsStarted = 0;
    }
#else
    g_packMounted = 0;
#endif
}

/* Opens the packed copy, or NULL when the pack does not have it. */
static AssetFile *AssetIO_OpenPacked(const char *path, char *virtual_path, size_t capacity)
{
    AssetFile *file;

    if (!g_packMounted || !AssetIO_VirtualPath(path, virtual_path, capacity)) {
        return NULL;
    }
#ifdef MUGEN_PHYSFS
    {
        PHYSFS_File *handle = PHYSFS_openRead(virtual_path);

        if (handle == NULL) {
            return NULL;
        }
        file = Mem_Calloc(1, sizeof(AssetFile));
        if (file == NULL) {
            PHYSFS_close(handle);
            return NULL;
        }
        file->packed = 1;
        file->handle = handle;
        return file;
    }
#else
    (void)file;
    return NULL;
#endif
}

int AssetIO_Exists(const char *path)
{
    char virtual_path[ASSETIO_PATH_MAX];
    FILE *fp;

    if (path == NULL || path[0] == '\0') {
        return 0;
    }
    fp = Compat_Fopen(path, "rb");
    if (fp != NULL) {
        fclose(fp);
        return 1;
    }
    if (!g_packMounted || !AssetIO_VirtualPath(path, virtual_path, sizeof(virtual_path))) {
        return 0;
    }
#ifdef MUGEN_PHYSFS
    {
        /* Opening, not PHYSFS_exists: a directory entry, or one the archiver
         * cannot decompress, is not something the engine can read. */
        PHYSFS_File *handle = PHYSFS_openRead(virtual_path);

        if (handle != NULL) {
            PHYSFS_close(handle);
            return 1;
        }
    }
#endif
    return 0;
}

AssetFile *AssetIO_Open(const char *path, const char *mode)
{
    AssetFile *file;
    FILE *fp;
    char virtual_path[ASSETIO_PATH_MAX];

    if (path == NULL || path[0] == '\0') {
        return NULL;
    }
    /* Loose first, and the mode is handed over unchanged: text mode, and the
     * backslash translation Compat_Fopen does for POSIX, must behave exactly as
     * they did before this layer existed. */
    fp = Compat_Fopen(path, mode);
    if (fp != NULL) {
        file = Mem_Calloc(1, sizeof(AssetFile));
        if (file == NULL) {
            fclose(fp);
            return NULL;
        }
        file->fp = fp;
        return file;
    }
    return AssetIO_OpenPacked(path, virtual_path, sizeof(virtual_path));
}

int AssetFile_IsPacked(const AssetFile *file)
{
    return file != NULL && file->packed;
}

long AssetFile_Read(void *buf, long size, AssetFile *file)
{
    if (file == NULL || size <= 0) {
        return 0;
    }
    if (!file->packed) {
        size_t n = fread(buf, 1, (size_t)size, file->fp);

        if (n < (size_t)size) {
            if (ferror(file->fp)) {
                file->error = 1;
            } else {
                file->eof = 1;
            }
        }
        return (long)n;
    }
#ifdef MUGEN_PHYSFS
    {
        PHYSFS_sint64 n = PHYSFS_readBytes((PHYSFS_File *)file->handle, buf, (PHYSFS_uint64)size);

        if (n < 0) {
            file->error = 1;
            return -1;
        }
        if (n < (PHYSFS_sint64)size) {
            file->eof = 1;
        }
        return (long)n;
    }
#else
    file->error = 1;
    return -1;
#endif
}

int AssetFile_Seek(AssetFile *file, long offset, int origin)
{
    if (file == NULL) {
        return -1;
    }
    if (!file->packed) {
        if (fseek(file->fp, offset, origin) != 0) {
            file->error = 1;
            return -1;
        }
        file->eof = 0;
        return 0;
    }
#ifdef MUGEN_PHYSFS
    {
        /* PhysicsFS seeks to an absolute offset only, so the other two origins
         * are resolved against the current position and the length. */
        PHYSFS_File *handle = (PHYSFS_File *)file->handle;
        PHYSFS_sint64 base;

        if (origin == SEEK_SET) {
            base = 0;
        } else if (origin == SEEK_CUR) {
            base = PHYSFS_tell(handle);
        } else if (origin == SEEK_END) {
            base = PHYSFS_fileLength(handle);
        } else {
            file->error = 1;
            return -1;
        }
        if (base < 0 || base + offset < 0) {
            file->error = 1;
            return -1;
        }
        if (!PHYSFS_seek(handle, (PHYSFS_uint64)(base + offset))) {
            file->error = 1;
            return -1;
        }
        file->eof = 0;
        return 0;
    }
#else
    file->error = 1;
    return -1;
#endif
}

long AssetFile_Tell(AssetFile *file)
{
    if (file == NULL) {
        return -1;
    }
    if (!file->packed) {
        return ftell(file->fp);
    }
#ifdef MUGEN_PHYSFS
    {
        PHYSFS_sint64 pos = PHYSFS_tell((PHYSFS_File *)file->handle);

        return (pos < 0 || pos > 0x7FFFFFFF) ? -1 : (long)pos;
    }
#else
    return -1;
#endif
}

long AssetFile_Size(AssetFile *file)
{
    if (file == NULL) {
        return -1;
    }
    if (!file->packed) {
        long cur = ftell(file->fp);
        long size;

        if (fseek(file->fp, 0, SEEK_END) != 0) {
            return -1;
        }
        size = ftell(file->fp);
        if (fseek(file->fp, cur, SEEK_SET) != 0) {
            return -1;
        }
        return size;
    }
#ifdef MUGEN_PHYSFS
    {
        PHYSFS_sint64 size = PHYSFS_fileLength((PHYSFS_File *)file->handle);

        return (size < 0 || size > 0x7FFFFFFF) ? -1 : (long)size;
    }
#else
    return -1;
#endif
}

int AssetFile_Eof(const AssetFile *file)
{
    return file != NULL && file->eof;
}

int AssetFile_Error(const AssetFile *file)
{
    return file != NULL && file->error;
}

void AssetFile_Close(AssetFile *file)
{
    if (file == NULL) {
        return;
    }
    if (file->packed) {
#ifdef MUGEN_PHYSFS
        if (file->handle != NULL) {
            PHYSFS_close((PHYSFS_File *)file->handle);
        }
#endif
    } else if (file->fp != NULL) {
        fclose(file->fp);
    }
    free(file);
}

FILE *AssetFile_DetachFile(AssetFile *file)
{
    FILE *fp;

    if (file == NULL || file->packed) {
        return NULL;
    }
    fp = file->fp;
    file->fp = NULL;
    free(file);
    return fp;
}
