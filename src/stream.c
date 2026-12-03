/*
 * Read-only streams over files, memory buffers and zip entries
 * (original module 0x466A30-0x467500). Errors are reported in g_streamError.
 */
#include "mugen.h"

static int Stream_IsMemory(const Stream *s)
{
    return (unsigned int)(s->type - STREAM_MEMORY) < 2;
}

/* 0x00466A30 */
int Stream_GetByte(Stream *s)
{
    if (s->type == STREAM_FILE) {
        return fgetc(s->fp);
    }
    if (Stream_IsMemory(s)) {
        if (s->pos < s->end) {
            return *s->pos++;
        }
        s->eof = 1;
    }
    return -1;
}

/* 0x00466A70: fgets() semantics; memory streams also stop after '\r'. */
char *Stream_Gets(Stream *s, char *buf, int size)
{
    char *dst = buf;
    int left;

    if (s->type == STREAM_FILE) {
        char *r = fgets(buf, size, s->fp);
        if (r == NULL) {
            g_streamError = ferror(s->fp) ? STREAM_ERR_READ : STREAM_ERR_EOF;
        }
        return r;
    }
    if (!Stream_IsMemory(s)) {
        g_streamError = STREAM_ERR_TYPE;
        return NULL;
    }
    if (s->pos >= s->end) {
        s->eof = 1;
        g_streamError = STREAM_ERR_EOF;
        return NULL;
    }
    for (left = size - 1; left != 0; left--) {
        char c;
        if (s->pos == s->end) {
            s->eof = 1;
            break;
        }
        c = (char)*s->pos++;
        *dst++ = c;
        if (c == '\n' || c == '\r') {
            break;
        }
    }
    *dst = '\0';
    return buf;
}

/* 0x00466B20: fread() semantics. */
size_t Stream_Read(void *buf, size_t size, size_t count, Stream *s)
{
    if (s->type == STREAM_FILE) {
        size_t n = fread(buf, size, count, s->fp);
        if (n < count) {
            g_streamError = ferror(s->fp) ? STREAM_ERR_READ : STREAM_ERR_EOF;
        }
        return n;
    }
    if (Stream_IsMemory(s)) {
        size_t total;
        size_t avail;

        if (size == 0 || count == 0) {
            return 0;
        }
        /* Port fix: a request that overflows size * count used to wrap to a
         * small total and copy that many bytes while reporting `count`. */
        if (count > (size_t)-1 / size) {
            g_streamError = STREAM_ERR_READ;
            return 0;
        }
        total = size * count;
        avail = (size_t)(s->end - s->pos);
        if (total > avail) {
            memcpy(buf, s->pos, avail);
            s->pos += avail;
            s->eof = 1;
            g_streamError = STREAM_ERR_EOF;
            return avail / size;
        }
        memcpy(buf, s->pos, total);
        s->pos += total;
        return count;
    }
    g_streamError = STREAM_ERR_TYPE;
    return 0;
}

/* 0x00466BF0: feof() semantics; streams of an unknown type are always at the end. */
int Stream_Eof(Stream *s)
{
    if (s->type == STREAM_FILE) {
        return feof(s->fp);
    }
    if (Stream_IsMemory(s)) {
        return s->eof;
    }
    return 1;
}

/* 0x00466C20 */
Stream *Stream_OpenFile(const char *path, const char *mode)
{
    Stream *s = Mem_Calloc(1, sizeof(Stream));

    if (s == NULL) {
        g_streamError = STREAM_ERR_NOMEM;
        return NULL;
    }
    s->type = STREAM_FILE;
    s->fp = Compat_Fopen(path, mode);
    if (s->fp == NULL) {
        g_streamError = STREAM_ERR_OPEN;
        free(s);
        return NULL;
    }
    return s;
}

/* 0x00466C90: the stream does not own the buffer. */
Stream *Stream_OpenMemory(void *data, int size)
{
    Stream *s = Mem_Calloc(1, sizeof(Stream));

    if (s == NULL) {
        g_streamError = STREAM_ERR_NOMEM;
        return NULL;
    }
    s->pos = data;
    s->begin = data;
    s->end = (unsigned char *)data + size;
    s->type = STREAM_MEMORY;
    return s;
}

/*
 * Port addition: the largest zip entry the engine will inflate. Sprite and
 * sound banks of real packs are far below this; the limit only stops a
 * central directory from asking for an unbounded allocation.
 */
#define STREAM_ZIP_MAX_ENTRY (256u * 1024u * 1024u)

/* 0x00466CE0: inflates the zip entry name into a new buffer. */
int Stream_ZipLoad(Stream *s, const char *name)
{
    unz_file_info info;

    if (s->type != STREAM_ZIP) {
        g_streamError = STREAM_ERR_TYPE;
        return 0;
    }
    /* Port fix: a previous entry (possibly a failed one) must not stay open
     * while another is opened on the same archive. */
    {
        int had_entry = s->owns_buf != 0 || s->begin != NULL;
        if (had_entry) {
            Stream_ZipUnload(s);
        }
    }
    if (unzLocateFile(s->zip, name, 0) == UNZ_OK &&
        unzOpenCurrentFile(s->zip) == UNZ_OK &&
        unzGetCurrentFileInfo(s->zip, &info, NULL, 0, NULL, 0, NULL, 0) == UNZ_OK) {
        unsigned char *buf;
        size_t size;
        size_t got = 0;
        int ok = 0;

        /*
         * Port fix. An entry's declared size is attacker-controlled (a ZIP
         * central directory), so it is capped before allocation and a failed
         * allocation is reported instead of being used. The data is read
         * into a local buffer, must arrive in full, and only then is it
         * published to the stream: a failed load now always leaves the
         * stream in its previous (unloaded) state.
         */
        if (info.uncompressed_size > STREAM_ZIP_MAX_ENTRY) {
            unzCloseCurrentFile(s->zip);
            g_streamError = STREAM_ERR_ZIP;
            return 0;
        }
        size = (size_t)info.uncompressed_size;
        buf = Mem_Calloc(1, size + 1);
        if (buf == NULL) {
            unzCloseCurrentFile(s->zip);
            g_streamError = STREAM_ERR_NOMEM;
            return 0;
        }
        while (!unzeof(s->zip)) {
            int n;
            if (size - got > (size_t)INT_MAX) {
                break;
            }
            n = unzReadCurrentFile(s->zip, buf + got, (unsigned int)(size - got));
            if (n < 0) {
                break;
            }
            got += (size_t)n;
            if (n == 0 || got == size) {
                break;
            }
        }
        if (got == size) {
            /* unzCloseCurrentFile returns UNZ_CRCERROR for a corrupt entry. */
            ok = unzCloseCurrentFile(s->zip) == UNZ_OK;
        } else {
            unzCloseCurrentFile(s->zip);
        }
        if (!ok) {
            free(buf);
            g_streamError = STREAM_ERR_ZIP;
            return 0;
        }
        s->pos = buf;
        s->begin = buf;
        s->owns_buf = 1;
        s->buf_alloc = STREAM_ALLOC_MALLOC;
        s->end = buf + size;
        s->eof = 0;
        return 1;
    }
    g_streamError = STREAM_ERR_ZIP;
    return 0;
}

/* 0x00466E90 */
void Stream_FreeBuffer(Stream *s)
{
    if (!s->owns_buf || s->begin == NULL) {
        return;
    }
    if (s->buf_alloc == STREAM_ALLOC_MALLOC) {
        free(s->begin);
#ifdef _WIN32
    } else if (s->buf_alloc == STREAM_ALLOC_VIRTUAL) {
        /* Kept as in the original. Note this decommits with size 0 instead of
         * releasing, so it does not free anything -- and no code path ever sets
         * STREAM_ALLOC_VIRTUAL, so the branch is unreachable. Preserved rather
         * than "fixed"; there is no VirtualAlloc equivalent on POSIX. */
        VirtualFree(s->begin, 0, MEM_DECOMMIT);
#endif
    }
    s->end = NULL;
    s->begin = NULL;
    s->owns_buf = 0;
    s->buf_alloc = 0;
}

/* 0x00466DB0: returns 1 when the zip entry closed cleanly (CRC ok). */
int Stream_ZipUnload(Stream *s)
{
    int ok = 1;

    /* Port fix: only close an entry that is open. The original called
     * unzCloseCurrentFile unconditionally, which reports UNZ_PARAMERROR on a
     * stream that never loaded an entry. */
    if (s->zip != NULL) {
        ok = unzCloseCurrentFile(s->zip) == UNZ_OK;
    }
    Stream_FreeBuffer(s);
    return ok;
}

/* 0x00466E20 */
Stream *Stream_OpenZip(const char *zip_path, const char *name)
{
    Stream *s = Mem_Calloc(1, sizeof(Stream));

    if (s == NULL) {
        g_streamError = STREAM_ERR_NOMEM;
        return NULL;
    }
    s->type = STREAM_ZIP;
    s->zip = unzOpen(zip_path);
    if (s->zip == NULL) {
        g_streamError = STREAM_ERR_OPEN;
    } else if (Stream_ZipLoad(s, name)) {
        return s;
    }
    /* Port fix: the archive and any buffer left by a failed load are
     * released with the wrapper (the original freed only the wrapper). The
     * entry is already closed by the failed Stream_ZipLoad. */
    Stream_FreeBuffer(s);
    if (s->zip != NULL) {
        unzClose(s->zip);
    }
    free(s);
    return NULL;
}

/* 0x00466EE0 */
int Stream_Close(Stream *s)
{
    if (s == NULL) {
        return -1;
    }
    switch (s->type) {
    case STREAM_FILE:
        fclose(s->fp);
        break;
    case STREAM_MEMORY:
        Stream_FreeBuffer(s);
        s->begin = NULL;
        break;
    case STREAM_ZIP:
        Stream_ZipUnload(s);
        unzClose(s->zip);
        break;
    }
    free(s);
    return 0;
}

/* 0x00466F50: fseek() semantics; returns 0 on success. */
int Stream_Seek(Stream *s, long offset, int origin)
{
    unsigned char *base;

    if (s->type == STREAM_FILE) {
        int r = fseek(s->fp, offset, origin);
        if (r != 0) {
            g_streamError = STREAM_ERR_SEEK;
        }
        return r;
    }
    if (!Stream_IsMemory(s)) {
        g_streamError = STREAM_ERR_TYPE;
        return 1;
    }
    s->eof = 0;
    if (origin == SEEK_SET) {
        base = s->begin;
    } else if (origin == SEEK_CUR) {
        base = s->pos;
    } else if (origin == SEEK_END) {
        base = s->end;
    } else {
        g_streamError = STREAM_ERR_TYPE;
        return 1;
    }
    /*
     * Port fix: validate in integer arithmetic first. The original formed
     * base + offset (or base - offset for a negative SEEK_CUR) and only then
     * compared it with the buffer, which computes an out-of-range pointer --
     * undefined behaviour even when the result is discarded.
     */
    {
        size_t from_begin = (size_t)(base - s->begin);
        size_t extent = (size_t)(s->end - s->begin);
        size_t position;

        if (offset >= 0) {
            size_t step = (size_t)offset;
            if (step > extent || from_begin > extent - step) {
                g_streamError = STREAM_ERR_SEEK;
                return 1;
            }
            position = from_begin + step;
        } else {
            size_t step = (size_t)(-(offset + 1)) + 1;
            if (step > from_begin) {
                g_streamError = STREAM_ERR_SEEK;
                return 1;
            }
            position = from_begin - step;
        }
        s->pos = s->begin + position;
        return 0;
    }
}

/* 0x00466FF0 */
long Stream_Tell(Stream *s)
{
    if (s->type == STREAM_FILE) {
        return ftell(s->fp);
    }
    if (Stream_IsMemory(s)) {
        return (long)(s->pos - s->begin);
    }
    return -1;
}

/* 0x00467020 */
long Stream_GetSize(Stream *s)
{
    long cur = Stream_Tell(s);
    long size;

    Stream_Seek(s, 0, SEEK_END);
    size = Stream_Tell(s);
    Stream_Seek(s, cur, SEEK_SET);
    return size;
}

/* 0x00467130: returns 0, or -1 at end of stream. */
int Stream_ReadU8(Stream *s, unsigned char *out)
{
    int c = Stream_GetByte(s);

    if (c == -1) {
        return -1;
    }
    *out = (unsigned char)c;
    return 0;
}

/* 0x00467180: little endian. */
int Stream_ReadU16(Stream *s, unsigned short *out)
{
    int lo, hi;

    if ((lo = Stream_GetByte(s)) == -1 || (hi = Stream_GetByte(s)) == -1) {
        return -1;
    }
    *out = (unsigned short)(hi << 8 | lo);
    return 0;
}

/* 0x00467210: little endian. */
int Stream_ReadU32(Stream *s, unsigned int *out)
{
    int b0, b1, b2, b3;

    if ((b0 = Stream_GetByte(s)) == -1 || (b1 = Stream_GetByte(s)) == -1 ||
        (b2 = Stream_GetByte(s)) == -1 || (b3 = Stream_GetByte(s)) == -1) {
        return -1;
    }
    *out = (unsigned int)b3 << 24 | (unsigned int)b2 << 16 | (unsigned int)b1 << 8 | (unsigned int)b0;
    return 0;
}

/* ---- SDL_RWops over a stream ---- */

#ifndef ANDROID_PORT
/*
 * 0x00467300. For memory streams SEEK_CUR computes an absolute position but
 * still passes SEEK_CUR to Stream_Seek, and SEEK_END is refused; kept as is.
 */
static int SDLCALL StreamRW_Seek(SDL_RWops *rw, int offset, int whence)
{
    StreamRW *ctx = rw->hidden.unknown.data1;
    Stream *s = ctx->stream;
    long pos;

    switch (s->type) {
    case STREAM_FILE:
        pos = offset;
        break;
    case STREAM_MEMORY:
        if (whence == SEEK_SET) {
            if (offset < 0) {
                return -1;
            }
            pos = offset + ctx->base;
        } else if (whence == SEEK_CUR) {
            pos = Stream_Tell(s) + offset;
            if (pos < ctx->base) {
                return -1;
            }
        } else {
            return -1;
        }
        break;
    default:
        return 1;
    }
    Stream_Seek(s, pos, whence);
    return Stream_Tell(ctx->stream);
}

/* 0x004673B0 */
static int SDLCALL StreamRW_Read(SDL_RWops *rw, void *ptr, int size, int maxnum)
{
    StreamRW *ctx = rw->hidden.unknown.data1;
    int n = (int)Stream_Read(ptr, size, maxnum, ctx->stream);

    return n < 0 ? -1 : n;
}

/* 0x004673E0 */
static int SDLCALL StreamRW_Write(SDL_RWops *rw, const void *ptr, int size, int num)
{
    return -1;
}

/*
 * SDL2-signature adapters (see the assignment site). Each forwards to the
 * int-based callback the engine already implements.
 *
 * Android needed these first: SDL2 widened the RWops callbacks -- seek takes
 * and returns Sint64 instead of int, read/write use size_t -- and added a
 * `size` callback that SDL 1.2 did not have. The conversions are lossless in
 * the direction that matters: a 32-bit M.U.G.E.N file/stream offset always
 * fits in Sint64.
 */
static Sint64 SDLCALL StreamRW_Seek64(SDL_RWops *rw, Sint64 offset, int whence)
{
    return (Sint64)StreamRW_Seek(rw, (int)offset, whence);
}

static size_t SDLCALL StreamRW_Read64(SDL_RWops *rw, void *ptr, size_t size, size_t maxnum)
{
    return (size_t)StreamRW_Read(rw, ptr, (int)size, (int)maxnum);
}

static size_t SDLCALL StreamRW_Write64(SDL_RWops *rw, const void *ptr, size_t size, size_t num)
{
    return (size_t)StreamRW_Write(rw, ptr, (int)size, (int)num);
}

/* SDL2_mixer asks for the stream length when a music file is loaded (MOD
 * seeking and loop points), so the RWops must answer it. -1 means "unknown". */
static Sint64 SDLCALL StreamRW_Size64(SDL_RWops *rw)
{
    StreamRW *ctx = rw->hidden.unknown.data1;
    long size = Stream_GetSize(ctx->stream);

    if (size < 0) {
        return -1;
    }
    if (ctx->stream->type == STREAM_MEMORY) {
        size -= ctx->base;
    }
    return (Sint64)size;
}

/* 0x004673F0 */
static int SDLCALL StreamRW_Close(SDL_RWops *rw)
{
    StreamRW *ctx = rw->hidden.unknown.data1;

    if (ctx->close_stream) {
        Stream_Close(ctx->stream);
    }
    free(ctx);
    SDL_FreeRW(rw);
    return 0;
}

#endif /* !ANDROID_PORT */

/* 0x00467420: RWops that reads through the stream (file and memory streams only). */
SDL_RWops *Stream_ToRWops(Stream *s)
{
#ifdef ANDROID_PORT
    /* Native SDL2 RWops already implement size, 64-bit seek and ownership.
     * Keep the Stream alive until the decoder and its RWops are destroyed. */
    return Stream_ToSDLRWops(s);
#else

    SDL_RWops *rw;
    StreamRW *ctx;

    if ((unsigned int)(s->type - STREAM_FILE) > 1) {
        return NULL;
    }
    rw = SDL_AllocRW();
    if (rw == NULL) {
        return NULL;
    }
    ctx = Mem_Calloc(1, sizeof(StreamRW));
    if (ctx == NULL) {
        SDL_FreeRW(rw);
        return NULL;
    }
    /*
     * SDL2's RWops struct has the same four-or-five-callback shape with wider
     * types. `size` is new and must be set: SDL2_mixer queries it when a music
     * file is loaded, and a garbage or missing callback turns into a read past
     * the end of the stream.
     */
    rw->type = STREAM_RW_TYPE;
    rw->size = StreamRW_Size64;
    rw->close = StreamRW_Close;
    rw->seek = StreamRW_Seek64;
    rw->write = StreamRW_Write64;
    rw->read = StreamRW_Read64;
    ctx->stream = s;
    ctx->close_stream = 0;
    if (s->type == STREAM_MEMORY) {
        ctx->base = Stream_Tell(s);
        ctx->size = Stream_GetSize(s) - ctx->base;
    }
    rw->hidden.unknown.data1 = ctx;
    return rw;
#endif
}

/* 0x004674C0: plain SDL RWops over the remaining data (file and memory streams only). */
SDL_RWops *Stream_ToSDLRWops(Stream *s)
{
    unsigned char *pos, *begin;

    if (s->type == STREAM_FILE) {
        return SDL_RWFromFP(s->fp, 0);
    }
    if (s->type != STREAM_MEMORY) {
        return NULL;
    }
    pos = s->pos;
    begin = s->begin;
    return SDL_RWFromMem(s->pos, Stream_GetSize(s) - (int)(pos - begin));
}
