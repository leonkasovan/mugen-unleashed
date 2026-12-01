/*
 * Asset I/O and asset-pack checks (docs/FILE_IO_PLAN.md).
 *
 * Builds a small fixture: a loose asset tree and a ZIP holding the same paths
 * plus entries the tree does not have. It then checks the rules the engine
 * depends on -- a loose file wins over the pack, the pack answers only for what
 * the tree lacks, text and binary reads agree with a loose file, and a path
 * that would leave the pack is refused.
 *
 * usage: test_assetio <workdir>
 *
 * The workdir is created and filled, and the test then runs inside it: an asset
 * path in the engine is relative to the game root, so that is the only honest
 * way to exercise the layer. Nothing outside the workdir is written.
 *
 * The archive is written by the small ZIP writer below rather than by a library
 * because the engine only vendors minizip's *reader* (third_party/minizip-0.15
 * has unzip.c, no zip.c). Deflate comes from zlib, which the engine already
 * links; the writer emits stored and deflated entries so both archiver paths
 * are covered.
 *
 * With MUGEN_PHYSFS=0 the packed half is skipped and the layer's refusal of a
 * pack request is checked instead.
 */
#include "mugen.h"
#ifdef MUGEN_PHYSFS
#include <zlib.h>
#endif

#ifdef _WIN32
#include <direct.h>
#define TEST_MKDIR(path) _mkdir(path)
#define TEST_CHDIR(path) _chdir(path)
#else
#include <sys/stat.h>
#include <unistd.h>
#define TEST_MKDIR(path) mkdir(path, 0777)
#define TEST_CHDIR(path) chdir(path)
#endif

#define TEST_PATH_MAX 0x400

static int g_failures;
static int g_checks;

static void Fail(const char *what, const char *detail)
{
    printf("FAIL: %s%s%s\n", what, (detail != NULL) ? ": " : "", (detail != NULL) ? detail : "");
    g_failures++;
}

static void Check(int ok, const char *what)
{
    g_checks++;
    if (!ok) {
        Fail(what, NULL);
    }
}

/* Creates every component of a directory path that does not exist yet. */
static void MakeDirs(const char *path)
{
    char buf[TEST_PATH_MAX];
    size_t i;

    if (strlen(path) >= sizeof(buf)) {
        Fail("MakeDirs: path too long", path);
        return;
    }
    strcpy(buf, path);
    for (i = 1; buf[i] != '\0'; i++) {
        if (buf[i] == '/' || buf[i] == '\\') {
            char saved = buf[i];
            buf[i] = '\0';
            TEST_MKDIR(buf);
            buf[i] = saved;
        }
    }
    TEST_MKDIR(buf);
}

static int WriteFixture(const char *path, const void *data, size_t size)
{
    FILE *fp = fopen(path, "wb");
    int ok;

    if (fp == NULL) {
        return 0;
    }
    ok = (size == 0) || (fwrite(data, 1, size, fp) == size);
    fclose(fp);
    return ok;
}

#ifdef MUGEN_PHYSFS
/* ------------------------------------------------------------- ZIP writer */

typedef struct ZipEntry {
    char name[128];
    unsigned char *data;
    unsigned size;
    unsigned method;      /* 0 stored, 8 deflated */
    unsigned char *payload;
    unsigned payload_size;
    unsigned crc;
    unsigned offset;
} ZipEntry;

typedef struct ZipWriter {
    ZipEntry entries[16];
    int count;
} ZipWriter;

static void Put16(unsigned char *p, unsigned v)
{
    p[0] = (unsigned char)(v & 0xFF);
    p[1] = (unsigned char)((v >> 8) & 0xFF);
}

static void Put32(unsigned char *p, unsigned long v)
{
    p[0] = (unsigned char)(v & 0xFF);
    p[1] = (unsigned char)((v >> 8) & 0xFF);
    p[2] = (unsigned char)((v >> 16) & 0xFF);
    p[3] = (unsigned char)((v >> 24) & 0xFF);
}

/* Raw deflate (no zlib wrapper), which is what a ZIP entry holds. */
static int DeflateRaw(const unsigned char *src, unsigned size, unsigned char **out, unsigned *out_size)
{
    z_stream z;
    unsigned char *buf;
    unsigned capacity = size + (size / 2) + 128;
    int result;

    buf = malloc(capacity);
    if (buf == NULL) {
        return 0;
    }
    memset(&z, 0, sizeof(z));
    if (deflateInit2(&z, 9, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
        free(buf);
        return 0;
    }
    z.next_in = (Bytef *)src;
    z.avail_in = size;
    z.next_out = buf;
    z.avail_out = capacity;
    result = deflate(&z, Z_FINISH);
    if (result != Z_STREAM_END) {
        deflateEnd(&z);
        free(buf);
        return 0;
    }
    *out_size = capacity - z.avail_out;
    deflateEnd(&z);
    *out = buf;
    return 1;
}

static int ZipAdd(ZipWriter *zw, const char *name, const void *data, unsigned size, unsigned method)
{
    ZipEntry *entry;

    if (zw->count >= (int)(sizeof(zw->entries) / sizeof(zw->entries[0])) ||
        strlen(name) >= sizeof(zw->entries[0].name)) {
        return 0;
    }
    entry = &zw->entries[zw->count];
    memset(entry, 0, sizeof(*entry));
    strcpy(entry->name, name);
    entry->size = size;
    entry->method = method;
    entry->crc = (unsigned)crc32(0L, (const Bytef *)data, size);
    if (size > 0) {
        entry->data = malloc(size);
        if (entry->data == NULL) {
            return 0;
        }
        memcpy(entry->data, data, size);
    }
    if (method == 8) {
        if (!DeflateRaw(entry->data, size, &entry->payload, &entry->payload_size)) {
            return 0;
        }
    } else {
        entry->payload = entry->data;
        entry->payload_size = size;
    }
    zw->count++;
    return 1;
}

static void ZipFree(ZipWriter *zw)
{
    int i;

    for (i = 0; i < zw->count; i++) {
        if (zw->entries[i].method == 8) {
            free(zw->entries[i].payload);
        }
        free(zw->entries[i].data);
    }
    zw->count = 0;
}

static int ZipWrite(ZipWriter *zw, const char *path)
{
    unsigned char *buf;
    size_t capacity = 0, size = 0, central_size = 0;
    int i;
    FILE *fp;
    int ok;

    for (i = 0; i < zw->count; i++) {
        capacity += 30 + strlen(zw->entries[i].name) + zw->entries[i].payload_size +
                    46 + strlen(zw->entries[i].name);
    }
    capacity += 22;
    buf = calloc(1, capacity);
    if (buf == NULL) {
        return 0;
    }
    for (i = 0; i < zw->count; i++) {
        ZipEntry *e = &zw->entries[i];
        unsigned char *p = buf + size;
        size_t name_len = strlen(e->name);

        e->offset = (unsigned)size;
        Put32(p + 0, 0x04034b50UL);
        Put16(p + 4, 20);
        Put16(p + 6, 0);
        Put16(p + 8, e->method);
        Put16(p + 10, 0);
        Put16(p + 12, 0);
        Put32(p + 14, e->crc);
        Put32(p + 18, e->payload_size);
        Put32(p + 22, e->size);
        Put16(p + 26, (unsigned)name_len);
        Put16(p + 28, 0);
        memcpy(p + 30, e->name, name_len);
        size += 30 + name_len;
        if (e->payload_size > 0) {
            memcpy(buf + size, e->payload, e->payload_size);
            size += e->payload_size;
        }
    }
    for (i = 0; i < zw->count; i++) {
        ZipEntry *e = &zw->entries[i];
        unsigned char *p = buf + size + central_size;
        size_t name_len = strlen(e->name);

        Put32(p + 0, 0x02014b50UL);
        Put16(p + 4, 20);
        Put16(p + 6, 20);
        Put16(p + 8, 0);
        Put16(p + 10, e->method);
        Put16(p + 12, 0);
        Put16(p + 14, 0);
        Put32(p + 16, e->crc);
        Put32(p + 20, e->payload_size);
        Put32(p + 24, e->size);
        Put16(p + 28, (unsigned)name_len);
        Put16(p + 30, 0);
        Put16(p + 32, 0);
        Put16(p + 34, 0);
        Put16(p + 36, 0);
        Put32(p + 38, 0);
        Put32(p + 42, e->offset);
        memcpy(p + 46, e->name, name_len);
        central_size += 46 + name_len;
    }
    {
        unsigned char *p = buf + size + central_size;

        Put32(p + 0, 0x06054b50UL);
        Put16(p + 4, 0);
        Put16(p + 6, 0);
        Put16(p + 8, (unsigned)zw->count);
        Put16(p + 10, (unsigned)zw->count);
        Put32(p + 12, (unsigned long)central_size);
        Put32(p + 16, (unsigned long)size);
        Put16(p + 20, 0);
    }
    fp = fopen(path, "wb");
    if (fp == NULL) {
        free(buf);
        return 0;
    }
    ok = fwrite(buf, 1, size + central_size + 22, fp) == size + central_size + 22;
    fclose(fp);
    free(buf);
    return ok;
}

/* Reads a whole asset through the layer; returns bytes read or -1. */
static long ReadAll(const char *path, char *buf, size_t capacity)
{
    AssetFile *file = AssetIO_Open(path, "rb");
    long n;

    if (file == NULL) {
        return -1;
    }
    n = AssetFile_Read(buf, (long)capacity, file);
    AssetFile_Close(file);
    return n;
}

/* Compares every line two text streams yield. */
static int SameLines(Stream *a, Stream *b, const char *what)
{
    char la[0x200], lb[0x200];
    int line = 0;

    for (;;) {
        char *ra = Stream_Gets(a, la, sizeof(la));
        char *rb = Stream_Gets(b, lb, sizeof(lb));

        if ((ra == NULL) != (rb == NULL)) {
            printf("  line %d: one stream ended first (%s)\n", line, what);
            return 0;
        }
        if (ra == NULL) {
            return 1;
        }
        if (strcmp(la, lb) != 0) {
            printf("  line %d: \"%s\" vs \"%s\" (%s)\n", line, la, lb, what);
            return 0;
        }
        if (++line > 1000) {
            return 0;
        }
    }
}
#endif /* MUGEN_PHYSFS */

/* ------------------------------------------------------------------ checks */

/* What must hold with no pack mounted: the loose tree, unchanged. */
static void CheckLoose(void)
{
    char buf[0x200];
    AssetFile *file;
    long n;

    file = AssetIO_Open("chars/kfm/only-loose.txt", "rb");
    Check(file != NULL, "loose file opens");
    if (file != NULL) {
        Check(!AssetFile_IsPacked(file), "loose file is a native handle");
        n = AssetFile_Read(buf, sizeof(buf), file);
        Check(n == 11 && memcmp(buf, "loose-only\n", 11) == 0, "loose file content");
        AssetFile_Close(file);
    }
    Check(AssetIO_Exists("chars/kfm/only-loose.txt"), "AssetIO_Exists finds a loose file");
    Check(!AssetIO_Exists("chars/kfm/missing.txt"), "AssetIO_Exists rejects a missing file");
    Check(AssetIO_Open("chars/kfm/missing.txt", "rb") == NULL, "opening a missing file fails");
    Check(AssetIO_Open("chars/kfm/only-pack.txt", "rb") == NULL, "no pack: a pack-only path fails");
}

#ifdef MUGEN_PHYSFS
/* What must hold with the fixture pack mounted. */
static void CheckPacked(void)
{
    char buf[0x400];
    AssetFile *file;
    long n;

    Check(AssetIO_PackActive(), "pack is mounted");

    file = AssetIO_Open("chars/kfm/only-pack.txt", "rb");
    Check(file != NULL, "pack-only entry opens");
    if (file != NULL) {
        Check(AssetFile_IsPacked(file), "pack-only entry is a packed handle");
        n = AssetFile_Read(buf, sizeof(buf), file);
        Check(n == 10 && memcmp(buf, "pack-only\n", 10) == 0, "packed content");
        AssetFile_Close(file);
    }
    Check(AssetIO_Exists("chars/kfm/only-pack.txt"), "AssetIO_Exists finds a pack entry");

    /* Loose wins: the pack holds different bytes for the same path. */
    file = AssetIO_Open("chars/kfm/both.txt", "rb");
    Check(file != NULL, "shadowed path opens");
    if (file != NULL) {
        Check(!AssetFile_IsPacked(file), "loose file shadows the pack entry");
        n = AssetFile_Read(buf, sizeof(buf), file);
        Check(n == 6 && memcmp(buf, "loose\n", 6) == 0, "shadowed path reads the loose file");
        AssetFile_Close(file);
    }

    /* The player's own config stays the loose file even though the pack holds a
     * different one under the same name: config, saves and logs never come from
     * an archive. */
    file = AssetIO_Open("data/mugen.cfg", "rb");
    Check(file != NULL && !AssetFile_IsPacked(file), "data/mugen.cfg stays native");
    if (file != NULL) {
        n = AssetFile_Read(buf, sizeof(buf), file);
        Check(n == 7 && memcmp(buf, "[Misc]\n", 7) == 0, "data/mugen.cfg reads the loose file");
        AssetFile_Close(file);
    }

    /* Backslashes and a leading "./" name the same entry; an empty component is
     * not a path, and neither is one that climbs out of the archive. */
    Check(ReadAll("chars\\kfm\\only-pack.txt", buf, sizeof(buf)) == 10, "backslash spelling resolves");
    Check(ReadAll("./chars/kfm/only-pack.txt", buf, sizeof(buf)) == 10, "leading ./ is stripped");
    Check(AssetIO_Open("chars//kfm/only-pack.txt", "rb") == NULL, "empty component is refused");
    Check(AssetIO_Open("chars/kfm/../escape.txt", "rb") == NULL, "parent component is refused");
    Check(AssetIO_Open("/chars/kfm/only-pack.txt", "rb") == NULL, "rooted pack path is refused");
    Check(AssetIO_Open("chars/kfm/only-pack.txt:1", "rb") == NULL, "zip-entry syntax is not a pack path");

    /* Text parity: the packed copy must read exactly like the loose copy of the
     * same bytes, including CRLF handling and the end of the file. */
    {
        Stream *loose = Stream_OpenAssetFile("chars/kfm/crlf.txt", "rt");
        Stream *packed = Stream_OpenAssetFile("chars/kfm/crlf-packed.txt", "rt");

        Check(loose != NULL && packed != NULL, "CRLF streams open");
        if (loose != NULL && packed != NULL) {
            Check(loose->type == STREAM_FILE, "CRLF loose stream is a file stream");
            Check(packed->type == STREAM_PACKED, "CRLF packed stream is a packed stream");
            Check(SameLines(loose, packed, "crlf"), "CRLF text reads identically");
            /* SameLines has already read past the end on both, which is what
             * sets the flag in either kind: stdio sets feof on the empty read,
             * the packed stream sets it on the short one. */
            Check(Stream_Eof(loose) != 0 && Stream_Eof(packed) != 0,
                  "both streams report EOF after the last line");
        }
        if (loose != NULL) Stream_Close(loose);
        if (packed != NULL) Stream_Close(packed);
    }

    /* Binary parity: element counts, tell/seek/size and EOF. */
    {
        Stream *loose = Stream_OpenAssetFile("chars/kfm/bin.dat", "rb");
        Stream *packed = Stream_OpenAssetFile("chars/kfm/bin-deflated.dat", "rb");

        Check(loose != NULL && packed != NULL, "binary streams open");
        if (loose != NULL && packed != NULL) {
            unsigned char a[1024], b[1024];
            size_t na, nb;

            Check(Stream_GetSize(loose) == 1024, "loose binary size");
            Check(Stream_GetSize(packed) == 1024, "packed binary size");
            Check(Stream_Tell(loose) == 0 && Stream_Tell(packed) == 0,
                  "size query leaves both at the start");

            na = Stream_Read(a, 1, sizeof(a), loose);
            nb = Stream_Read(b, 1, sizeof(b), packed);
            Check(na == 1024 && nb == 1024, "read the whole file");
            Check(memcmp(a, b, sizeof(a)) == 0, "binary content matches");

            /* Reading exactly the last byte is not EOF yet in either kind:
             * stdio sets its flag on the read that comes up empty, and the
             * packed stream does the same. */
            Check(Stream_Eof(loose) == 0 && Stream_Eof(packed) == 0,
                  "the last byte does not report EOF");
            {
                unsigned char one;

                Check(Stream_Read(&one, 1, 1, loose) == 0 && Stream_Eof(loose) != 0,
                      "a loose read past the end sets EOF");
                Check(Stream_Read(&one, 1, 1, packed) == 0 && Stream_Eof(packed) != 0,
                      "a packed read past the end sets EOF");
            }

            Check(Stream_Seek(packed, 512, SEEK_SET) == 0, "absolute seek in a packed stream");
            Check(Stream_Tell(packed) == 512, "tell after seek");
            Check(Stream_Seek(packed, -256, SEEK_CUR) == 0, "relative seek in a packed stream");
            Check(Stream_Tell(packed) == 256, "tell after relative seek");
            Check(Stream_Seek(packed, -4, SEEK_END) == 0, "seek from the end of a packed stream");
            Check(Stream_Tell(packed) == 1020, "tell after end-relative seek");
            Check(Stream_Seek(packed, -1, SEEK_SET) != 0, "seek before the start is refused");
            Check(Stream_Seek(packed, 0, SEEK_SET) == 0, "rewind after a refused seek");

            /* The SDL_RWops adapter is what SDL_mixer and SDL_ttf use. */
            {
                SDL_RWops *rw = Stream_ToSDLRWops(packed);

                Check(rw != NULL, "packed stream yields an SDL_RWops");
                if (rw != NULL) {
                    unsigned char c[16];

                    Check(SDL_RWsize(rw) == 1024, "RWops size");
                    Check(SDL_RWseek(rw, 1000, RW_SEEK_SET) == 1000, "RWops seek");
                    Check(SDL_RWread(rw, c, 1, sizeof(c)) == 16, "RWops reads to the end");
                    Check(memcmp(c, b + 1000, 16) == 0, "RWops content matches");
                    SDL_RWclose(rw);
                }
            }
        }
        if (loose != NULL) Stream_Close(loose);
        if (packed != NULL) Stream_Close(packed);
    }

    Check(ReadAll("chars/kfm/nothing-here.txt", buf, sizeof(buf)) == -1, "missing pack entry fails");
    Check(ReadAll("chars/kfm/empty.bin", buf, sizeof(buf)) == 0, "empty pack entry reads as empty");

    /* Two opens of one entry are independent handles. */
    {
        AssetFile *one = AssetIO_Open("chars/kfm/bin.dat", "rb");
        AssetFile *two = AssetIO_Open("chars/kfm/bin.dat", "rb");

        Check(one != NULL && two != NULL, "the same entry opens twice");
        if (one != NULL && two != NULL) {
            Check(AssetFile_Read(buf, 8, one) == 8, "first handle reads");
            Check(AssetFile_Tell(two) == 0, "second handle keeps its own position");
            Check(AssetFile_Tell(one) == 8, "first handle keeps its own position");
        }
        if (one != NULL) AssetFile_Close(one);
        if (two != NULL) AssetFile_Close(two);
    }
}

static void CheckShutdown(void)
{
    char buf[0x40];

    AssetIO_Shutdown();
    Check(!AssetIO_PackActive(), "pack is unmounted");
    Check(ReadAll("chars/kfm/only-pack.txt", buf, sizeof(buf)) == -1,
          "pack entries are gone after shutdown");
    Check(AssetIO_Exists("chars/kfm/only-loose.txt"), "loose files still resolve after shutdown");

    /* A requested pack that cannot be mounted is an error, not a silent no-op. */
    AssetIO_SetPackPath("no-such-pack.zip");
    Check(!AssetIO_Startup(), "a missing pack fails to mount");
    Check(AssetIO_Error()[0] != '\0', "a failed mount explains itself");
    AssetIO_Shutdown();
    AssetIO_SetPackPath("");
}
#endif /* MUGEN_PHYSFS */

int main(int argc, char *argv[])
{
    const char *work;
    char path[TEST_PATH_MAX];
    static const char only_loose[] = "loose-only\n";
    static const char loose_both[] = "loose\n";
    static const char crlf[] = "a\r\nb\r\nc";
    char binary[1024];
#ifdef MUGEN_PHYSFS
    ZipWriter zw;
#endif
    unsigned i;

    if (argc < 2) {
        printf("usage: %s <workdir>\n", argv[0]);
        return 2;
    }
    work = argv[1];

    for (i = 0; i < sizeof(binary); i++) {
        binary[i] = (char)(i * 7 + 3);
    }
    MakeDirs(work);
    snprintf(path, sizeof(path), "%s/chars/kfm", work);
    MakeDirs(path);
    snprintf(path, sizeof(path), "%s/data", work);
    MakeDirs(path);

    snprintf(path, sizeof(path), "%s/chars/kfm/only-loose.txt", work);
    Check(WriteFixture(path, only_loose, sizeof(only_loose) - 1), "write loose-only fixture");
    snprintf(path, sizeof(path), "%s/chars/kfm/both.txt", work);
    Check(WriteFixture(path, loose_both, sizeof(loose_both) - 1), "write shadowed fixture");
    snprintf(path, sizeof(path), "%s/chars/kfm/crlf.txt", work);
    Check(WriteFixture(path, crlf, sizeof(crlf) - 1), "write CRLF fixture");
    snprintf(path, sizeof(path), "%s/chars/kfm/bin.dat", work);
    Check(WriteFixture(path, binary, sizeof(binary)), "write binary fixture");
    snprintf(path, sizeof(path), "%s/data/mugen.cfg", work);
    Check(WriteFixture(path, "[Misc]\n", 7), "write config fixture");

    /* The engine's asset paths are relative to the game root, so the test runs
     * from the tree it built. */
    if (TEST_CHDIR(work) != 0) {
        printf("FAIL: cannot enter %s\n", work);
        return 1;
    }

    CheckLoose();

#ifdef MUGEN_PHYSFS
    memset(&zw, 0, sizeof(zw));
    Check(ZipAdd(&zw, "chars/kfm/both.txt", "pack\n", 5, 0), "pack: shadowed entry");
    Check(ZipAdd(&zw, "chars/kfm/only-pack.txt", "pack-only\n", 10, 8), "pack: deflated entry");
    Check(ZipAdd(&zw, "chars/kfm/crlf-packed.txt", crlf, sizeof(crlf) - 1, 0), "pack: CRLF entry");
    Check(ZipAdd(&zw, "chars/kfm/bin-deflated.dat", binary, sizeof(binary), 8), "pack: deflated binary");
    Check(ZipAdd(&zw, "chars/kfm/empty.bin", "", 0, 0), "pack: empty entry");
    Check(ZipAdd(&zw, "chars/kfm/../escape.txt", "escape\n", 7, 0), "pack: traversal entry");
    Check(ZipAdd(&zw, "data/mugen.cfg", "packed\n", 7, 0), "pack: shadowed config");
    Check(ZipWrite(&zw, "pack.zip"), "pack: write archive");
    ZipFree(&zw);

    AssetIO_SetPackPath("pack.zip");
    if (!AssetIO_Startup()) {
        printf("FAIL: mount pack: %s\n", AssetIO_Error());
        g_failures++;
    } else {
        CheckPacked();
        CheckShutdown();
    }
#else
    printf("SKIP: packed checks (this build has no MUGEN_PHYSFS)\n");
    /* A pack the build cannot read is an error, not a silent no-op: the engine
     * must not look like it is reading a tree that is actually empty. */
    AssetIO_SetPackPath("pack.zip");
    Check(!AssetIO_Startup(), "a build without MUGEN_PHYSFS refuses a pack");
    Check(AssetIO_Error()[0] != '\0', "the refusal explains itself");
    AssetIO_SetPackPath("");
#endif

    printf("%d checks, %d failure(s)\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
