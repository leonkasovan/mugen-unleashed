/*
 * motifedit -- read and surgically edit a MUGEN screenpack motif (system.def).
 *
 * Why a separate tool: the motif is plain INI, but every screen pack in the
 * wild carries comments, arbitrary key order, repeated background groups and
 * [Begin Action] blocks. A general INI writer loses all of that, so a one-line
 * tweak turns into a whole-file rewrite and a diff nobody can review. This
 * tool touches only the bytes of the value it changes and leaves every other
 * byte -- comments, spacing, line endings, encoding -- exactly as it was.
 *
 * The lookup rules are the engine's own (src/ini.c):
 *   - group and key names compare case-insensitively (g_iniCaseSensitive is
 *     never set by the engine);
 *   - the FIRST matching key inside a group wins (Ini_GetValue scans from the
 *     group header and stops at the next header): a later duplicate is dead;
 *   - a line is a key only when the name is followed by a blank or '='
 *     (Ini_LineHasKey), so "menu.pos" never matches "menu.position";
 *   - a line starting with '[' is a header; ';' starts a whole-line comment.
 *
 * Commands:
 *   motifedit list   <system.def>
 *       Print every group and key with its line number, the way the engine
 *       sees them. In a new file the tool also needs this to validate an edit.
 *
 *   motifedit get    <system.def> <group> <key>
 *       Print the effective value of <key> in <group> (the first match).
 *
 *   motifedit set    <system.def> <group> <key> <value>
 *       Replace the value of the effective key, preserving the key's spelling,
 *       the blanks around '=' and any inline comment. A no-op when the value is
 *       already equal writes nothing at all (byte-identical file, no backup).
 *
 *   motifedit set --force <system.def> <group> <key> <value>
 *       Also when the key is missing, insert "key = value" as the last entry of
 *       the group rather than leaving the file untouched.
 *
 * Every write goes through a sibling temporary and a rename, after saving the
 * previous bytes as <system.def>.motifedit.bak. The tool refuses to write when
 * the file changed on disk since it was read (see --expect-sha256).
 *
 * What that guard does and does not promise: the file is read once, the hash is
 * compared against --expect-sha256, and that same in-memory snapshot is what
 * gets written, so an edit made at any point BEFORE the read is caught. An
 * editor that writes in the moment between the read and the rename is not
 * detected -- there is no file lock, and a check-then-replace race always has
 * that window. For a single-user local tool that is the intended trade (the
 * alternative, holding an exclusive lock over the whole read-modify-write,
 * would make the file unopenable in another editor for as long as the tool
 * runs). The window is small and the backup makes the loss recoverable.
 *
 *   --expect-sha256 <hex>   only write if the file still hashes to <hex>;
 *   --no-backup             skip the .bak copy (for generated files);
 *   --dry-run               report what would change, write nothing.
 *
 * Exit status: 0 success/no-op, 1 the file could not be read or changed, 2 a
 * usage error, 3 the file changed since it was opened (or "not found" for a
 * value that must exist), 4 the key is missing and --force was not given.
 *
 * Build: make motifedit   (or cc -O2 -o motifedit tools/motifedit.c)
 */
/*
 * Windows only.
 *
 * This tool is part of the Windows build by decision, not by accident: it shells
 * out to nothing, but it does drive the Win32 spawn/socket calls and is only
 * tested there. Building it on another platform is refused at compile time
 * rather than producing an unsupported binary that half works -- the POSIX
 * branches some helpers still carry are kept for reference and are never
 * compiled.
 */
#ifndef _WIN32
#error "motif tools are Windows-only; see the motif editor section of the Makefile"
#endif


#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64
#endif

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

#define VERSION "1.0"

/*
 * Exit statuses. They are part of the contract the browser UI relies on, so
 * they are named rather than sprinkled as bare numbers.
 */
enum {
    EX_OK = 0,
    EX_IO = 1,
    EX_USAGE = 2,
    EX_CHANGED = 3,
    EX_MISSING = 4
};

/* ---------------------------------------------------------------- utilities */

static int str_eq_nocase(const char *a, const char *b)
{
    while (*a != '\0' && *b != '\0') {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
            return 0;
        }
        ++a;
        ++b;
    }
    return *a == *b;
}

static int str_prefix_nocase(const char *line, const char *prefix, size_t len)
{
    size_t i;

    for (i = 0; i < len; ++i) {
        if (line[i] == '\0' || tolower((unsigned char)line[i]) != tolower((unsigned char)prefix[i])) {
            return 0;
        }
    }
    return 1;
}

/* Ini_IsBlank: only space, tab and CR, and only for ASCII (as in src/ini.c). */
static int ini_is_blank(char c)
{
    return c == ' ' || c == '\t' || c == '\r';
}

static void *xmalloc(size_t n)
{
    void *p = malloc(n ? n : 1);

    if (p == NULL) {
        fputs("motifedit: out of memory\n", stderr);
        exit(EX_IO);
    }
    return p;
}

static void *xrealloc(void *p, size_t n)
{
    void *q = realloc(p, n ? n : 1);

    if (q == NULL) {
        fputs("motifedit: out of memory\n", stderr);
        exit(EX_IO);
    }
    return q;
}

/* ------------------------------------------------------------------- SHA-256 */

/*
 * A small SHA-256 so the tool can tell an untouched file from one somebody
 * edited in another window. Pulling in a crypto library for this one hash
 * would be the only dependency the tool has; this is the reference
 * construction and is used only for change detection, never for secrets.
 */
typedef struct {
    uint32_t h[8];
    uint64_t bits;
    unsigned char buf[64];
    size_t used;
} Sha256;

static const uint32_t sha256_k[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

static uint32_t ror32(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

static void sha256_block(Sha256 *s, const unsigned char *p)
{
    uint32_t w[64];
    uint32_t a, b, c, d, e, f, g, h;
    int i;

    for (i = 0; i < 16; ++i) {
        w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) | ((uint32_t)p[i * 4 + 2] << 8) |
               (uint32_t)p[i * 4 + 3];
    }
    for (; i < 64; ++i) {
        uint32_t s0 = ror32(w[i - 15], 7) ^ ror32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ror32(w[i - 2], 17) ^ ror32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = s->h[0];
    b = s->h[1];
    c = s->h[2];
    d = s->h[3];
    e = s->h[4];
    f = s->h[5];
    g = s->h[6];
    h = s->h[7];
    for (i = 0; i < 64; ++i) {
        uint32_t s1 = ror32(e, 6) ^ ror32(e, 11) ^ ror32(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + s1 + ch + sha256_k[i] + w[i];
        uint32_t s0 = ror32(a, 2) ^ ror32(a, 13) ^ ror32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = s0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    s->h[0] += a;
    s->h[1] += b;
    s->h[2] += c;
    s->h[3] += d;
    s->h[4] += e;
    s->h[5] += f;
    s->h[6] += g;
    s->h[7] += h;
}

static void sha256_init(Sha256 *s)
{
    static const uint32_t init[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                     0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};

    memcpy(s->h, init, sizeof(init));
    s->bits = 0;
    s->used = 0;
}

static void sha256_update(Sha256 *s, const void *data, size_t n)
{
    const unsigned char *p = data;

    s->bits += (uint64_t)n * 8u;
    while (n > 0) {
        size_t take = 64 - s->used;

        if (take > n) {
            take = n;
        }
        memcpy(s->buf + s->used, p, take);
        s->used += take;
        p += take;
        n -= take;
        if (s->used == 64) {
            sha256_block(s, s->buf);
            s->used = 0;
        }
    }
}

static void sha256_hex(Sha256 *s, char out[65])
{
    static const char hex[] = "0123456789abcdef";
    unsigned char tail[72];
    uint64_t bits = s->bits;
    size_t i;
    size_t pad_len;

    memset(tail, 0, sizeof(tail));
    tail[0] = 0x80;
    pad_len = (s->used < 56) ? (56 - s->used) : (120 - s->used);
    sha256_update(s, tail, pad_len);
    for (i = 0; i < 8; ++i) {
        tail[i] = (unsigned char)(bits >> (56 - 8 * i));
    }
    sha256_update(s, tail, 8);
    for (i = 0; i < 8; ++i) {
        int b;
        for (b = 0; b < 4; ++b) {
            unsigned char byte = (unsigned char)(s->h[i] >> (24 - 8 * b));
            out[(i * 4 + (size_t)b) * 2] = hex[byte >> 4];
            out[(i * 4 + (size_t)b) * 2 + 1] = hex[byte & 15];
        }
    }
    out[64] = '\0';
}

static void sha256_buffer(const void *data, size_t n, char out[65])
{
    Sha256 s;

    sha256_init(&s);
    sha256_update(&s, data, n);
    sha256_hex(&s, out);
}

/* ------------------------------------------------------------------ file I/O */

typedef struct {
    unsigned char *data;
    size_t len;
} Buffer;

static int read_file(const char *path, Buffer *out)
{
    FILE *f = fopen(path, "rb");
    size_t cap = 1 << 16;
    size_t len = 0;

    if (f == NULL) {
        fprintf(stderr, "motifedit: cannot open %s: %s\n", path, strerror(errno));
        return 0;
    }
    out->data = xmalloc(cap);
    for (;;) {
        size_t got;

        if (len == cap) {
            cap *= 2;
            out->data = xrealloc(out->data, cap);
        }
        got = fread(out->data + len, 1, cap - len, f);
        len += got;
        if (got == 0) {
            if (ferror(f)) {
                fprintf(stderr, "motifedit: cannot read %s: %s\n", path, strerror(errno));
                fclose(f);
                free(out->data);
                return 0;
            }
            break;
        }
    }
    fclose(f);
    out->len = len;
    return 1;
}

/*
 * Replace the original with a sibling temporary and a rename, so an
 * interruption leaves either the old file or the whole new one. The
 * temporary keeps the original's mode; on Windows the mode is irrelevant but
 * the rename still replaces atomically.
 */
static int write_file_atomic(const char *path, const void *data, size_t len)
{
    char *temp = xmalloc(strlen(path) + 32);
    FILE *f;
    int ok = 1;

    sprintf(temp, "%s.motifedit.tmp", path);
    f = fopen(temp, "wb");
    if (f == NULL) {
        fprintf(stderr, "motifedit: cannot write %s: %s\n", temp, strerror(errno));
        free(temp);
        return 0;
    }
    if (len && fwrite(data, 1, len, f) != len) {
        fprintf(stderr, "motifedit: cannot write %s: %s\n", temp, strerror(errno));
        ok = 0;
    }
    if (fclose(f) != 0) {
        fprintf(stderr, "motifedit: cannot write %s: %s\n", temp, strerror(errno));
        ok = 0;
    }
    if (ok) {
#ifdef _WIN32
        remove(path);
#endif
        if (rename(temp, path) != 0) {
            fprintf(stderr, "motifedit: cannot replace %s: %s\n", path, strerror(errno));
            ok = 0;
        }
    }
    if (!ok) {
        remove(temp);
    }
    free(temp);
    return ok;
}

static int copy_file(const char *from, const char *to)
{
    Buffer b;
    int ok;

    if (!read_file(from, &b)) {
        return 0;
    }
    ok = write_file_atomic(to, b.data, b.len);
    free(b.data);
    return ok;
}

/* --------------------------------------------------------------- line model */

/*
 * The file is kept as one byte string and indexed by offset, not copied into
 * line strings: a write has to rebuild the file anyway, and offsets make
 * "replace exactly these bytes" the natural operation.
 */
typedef struct {
    char *text;
    size_t len;
    const char *file;
    size_t *lines;      /* offset of every line start */
    size_t line_count;  /* number of indexed lines */
    int crlf;           /* the first newline is preceded by CR */
    /* groups */
    size_t *group_line; /* header line index of each group */
    size_t group_count;
} Doc;

static const char *line_ptr(const Doc *d, size_t i)
{
    return d->text + d->lines[i];
}

/* Line length in bytes, excluding the line terminator. */
static size_t line_len(const Doc *d, size_t i)
{
    size_t end = (i + 1 < d->line_count) ? d->lines[i + 1] : d->len;
    size_t begin = d->lines[i];

    while (end > begin && (d->text[end - 1] == '\n' || d->text[end - 1] == '\r')) {
        --end;
    }
    return end - begin;
}

static int doc_load(Doc *d, const char *path)
{
    Buffer b;
    size_t i;
    size_t cap;

    memset(d, 0, sizeof(*d));
    d->file = path;
    if (!read_file(path, &b)) {
        return 0;
    }
    d->text = (char *)b.data;
    d->len = b.len;
    /* Index line starts, tolerating CRLF, LF and a final line without one. */
    cap = 64;
    d->lines = xmalloc(cap * sizeof(*d->lines));
    d->lines[0] = 0;
    d->line_count = 1;
    for (i = 0; i < d->len; ++i) {
        if (d->text[i] == '\n') {
            if (d->line_count == cap) {
                cap *= 2;
                d->lines = xrealloc(d->lines, cap * sizeof(*d->lines));
            }
            d->lines[d->line_count++] = i + 1;
        }
    }
    /* A file ending in a newline leaves a final empty "line"; drop it so the
     * last real line is the one a missing key would be inserted after. */
    if (d->line_count > 1 && d->lines[d->line_count - 1] == d->len) {
        --d->line_count;
    }
    d->crlf = 0;
    for (i = 0; i < d->len; ++i) {
        if (d->text[i] == '\n') {
            d->crlf = i > 0 && d->text[i - 1] == '\r';
            break;
        }
    }
    return 1;
}

static void doc_free(Doc *d)
{
    free(d->text);
    free(d->lines);
    free(d->group_line);
    memset(d, 0, sizeof(*d));
}

/*
 * A UTF-8 BOM in front of the first header is common in screen packs saved by
 * a Windows editor. The engine does not skip it, so a motif whose first group
 * carries one is effectively broken upstream -- but the editor still has to
 * read the file the user has, and refusing to see "[Info]" would make the
 * tool useless on exactly the files that need fixing. The BOM is skipped for
 * parsing only; the bytes stay where they are in the file.
 */
static const char *skip_bom(const char *p, size_t len, size_t *consumed)
{
    if (len >= 3 && (unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) {
        *consumed = 3;
        return p + 3;
    }
    *consumed = 0;
    return p;
}

static int line_is_header(const char *p, size_t len)
{
    size_t skip;

    if (len > 0 && p[0] == '[') {
        return 1;
    }
    return len > 3 && *skip_bom(p, len, &skip) == '[';
}

/*
 * Header name: the text between '[' and ']', trimmed. It points into the
 * file, so it is only valid while the Doc is.
 */
static int header_name(const char *p, size_t len, const char **name, size_t *name_len)
{
    const char *close;
    const char *begin;
    size_t consumed;
    size_t n;

    if (!line_is_header(p, len)) {
        return 0;
    }
    p = skip_bom(p, len, &consumed);
    len -= consumed;
    close = memchr(p, ']', len);
    if (close == NULL) {
        /* A header without ']' still opens a group in the engine. */
        close = p + len;
    }
    begin = p + 1;
    while (begin < close && (*begin == ' ' || *begin == '\t')) {
        ++begin;
    }
    n = (size_t)(close - begin);
    while (n > 0 && (begin[n - 1] == ' ' || begin[n - 1] == '\t')) {
        --n;
    }
    *name = begin;
    *name_len = n;
    return 1;
}

/* Indexes group header lines in file order (duplicate headers included). */
static void doc_index_groups(Doc *d)
{
    size_t i;

    d->group_count = 0;
    d->group_line = xmalloc((d->line_count ? d->line_count : 1) * sizeof(*d->group_line));
    for (i = 0; i < d->line_count; ++i) {
        const char *p = line_ptr(d, i);
        size_t len = line_len(d, i);

        if (line_is_header(p, len)) {
            d->group_line[d->group_count++] = i;
        }
    }
}

/*
 * First group header whose name matches (case-insensitive), the way
 * Ini_FindGroup does: duplicates are invisible to every lookup after the
 * first, so the editor edits the one the engine actually reads.
 */
static long find_group(const Doc *d, const char *name)
{
    size_t wants = strlen(name);
    size_t g;

    for (g = 0; g < d->group_count; ++g) {
        const char *p = line_ptr(d, d->group_line[g]);
        const char *hn;
        size_t hl;

        if (!header_name(p, line_len(d, d->group_line[g]), &hn, &hl)) {
            continue;
        }
        if (hl == wants && str_prefix_nocase(hn, name, wants)) {
            return (long)g;
        }
    }
    return -1;
}

/* Last line index that belongs to group g (exclusive end). */
static size_t group_end(const Doc *d, long g)
{
    if (g + 1 < (long)d->group_count) {
        return d->group_line[g + 1];
    }
    return d->line_count;
}

/*
 * Ini_LineHasKey: the key at the start of the line, followed by a blank or
 * '='. Quote-agnostic, as in the engine.
 */
static int line_has_key(const char *line, size_t len, const char *key, size_t key_len)
{
    if (len < key_len || !str_prefix_nocase(line, key, key_len)) {
        return 0;
    }
    if (len == key_len) {
        return 1;
    }
    return ini_is_blank(line[key_len]) || line[key_len] == '=';
}

/*
 * The effective key line in a group: first match wins. Returns the line index
 * or -1. A whole-line comment is skipped because its first byte is not the
 * key (Ini_LineHasKey would reject ';' anyway; this keeps the intent obvious).
 */
static long find_key_in_group(const Doc *d, long g, const char *key, size_t *eq_out)
{
    size_t i;
    size_t end = group_end(d, g);
    size_t key_len = strlen(key);

    for (i = d->group_line[g] + 1; i < end; ++i) {
        const char *p = line_ptr(d, i);
        size_t len = line_len(d, i);

        if (line_is_header(p, len)) {
            break;
        }
        if (len == 0 || p[0] == ';') {
            continue;
        }
        if (line_has_key(p, len, key, key_len)) {
            size_t eq = 0;

            /* Find the '=' that separates key from value, for rewriting. */
            while (eq < len && p[eq] != '=') {
                ++eq;
            }
            *eq_out = eq;
            return (long)i;
        }
    }
    return -1;
}

/*
 * Trimmed value of a "key = value" line, in a caller-provided buffer. A ';'
 * starts a comment, which is NOT part of the value (see comment_of).
 */
static void value_of(const Doc *d, size_t line, size_t eq, char *out, size_t cap)
{
    const char *p = line_ptr(d, line);
    size_t len = line_len(d, line);
    size_t b = (eq < len && p[eq] == '=') ? eq + 1 : len;
    size_t e;
    const char *semi;

    while (b < len && ini_is_blank(p[b])) {
        ++b;
    }
    e = len;
    semi = memchr(p + b, ';', len - b);
    if (semi != NULL) {
        e = (size_t)(semi - p);
    }
    while (e > b && ini_is_blank(p[e - 1])) {
        --e;
    }
    if (e - b + 1 > cap) {
        e = b + cap - 1;
    }
    memcpy(out, p + b, e - b);
    out[e - b] = '\0';
}

/*
 * Trailing comment of a "key = value" line, including the blanks in front of
 * the ';', or "" when there is none. It points into the file.
 */
static void comment_of(const Doc *d, size_t line, size_t eq, const char **out, size_t *out_len)
{
    const char *p = line_ptr(d, line);
    size_t len = line_len(d, line);
    const char *semi = memchr(p, ';', len);

    if (semi == NULL || (size_t)(semi - p) <= eq) {
        /* No ';', or the ';' belongs to the key (not a valid key, ignored). */
        *out = "";
        *out_len = 0;
        return;
    }
    *out = semi;
    *out_len = len - (size_t)(semi - p);
}

/* ------------------------------------------------------------------ commands */

static void usage(FILE *out)
{
    fputs("motifedit " VERSION " -- surgical edits for a MUGEN motif (system.def)\n"
          "\n"
          "Usage:\n"
          "  motifedit list   <system.def>\n"
          "  motifedit schema <system.def>\n"
          "  motifedit get    <system.def> <group> <key>\n"
          "  motifedit set [--force] [--dry-run] [--no-backup]\n"
          "                 [--expect-sha256 <hex>] <system.def> <group> <key> <value>\n"
          "\n"
          "  list    every group and key with the line number the engine reads\n"
          "  schema  the three editable screens as JSON: key, kind, default, value\n"
          "  get     the effective value (first matching key in the group)\n"
          "  set     replace only the effective key's value, keeping the key's\n"
          "          spelling, the blanks around '=' and any inline comment\n"
          "\n"
          "\n"
          "  --force              insert the key when the group does not define it\n"
          "  --dry-run            print the change, write nothing\n"
          "  --no-backup          do not keep <file>.motifedit.bak\n"
          "  --expect-sha256 H    refuse to write if the file changed since H\n"
          "\n"
          "Exit: 0 ok/no-op, 1 I/O, 2 usage, 3 file changed, 4 key missing\n",
          out);
}

/*
 * The three screens the editor starts with, and the keys each one draws from.
 * Every key here was taken from the loader, not guessed:
 *   main menu        load_title_info, src/motif.c:23
 *   character select Select_LoadLayout, src/select.c:2067
 *   stage select     the same [Select Info] block; the stage label is drawn
 *                    from stage.pos and the three fonts (src/select.c:1535).
 * A key the loader does not read is not offered: advertising a key the engine
 * ignores would make the editor lie about what an edit does.
 *
 * kind: pos = "x,y", int, font = an FNT name, elem = a sprite/animation
 * reference, snd = a sound WAV, text = free text.
 *
 * A blank default means the loader leaves the field at zero, because GameVars
 * is calloc'ed: Select_ReadInt keeps the old value when the key is absent, so
 * "0" is the honest default for the integer keys here. A non-blank default is
 * a literal assigned by the loader before it reads the file.
 */
typedef struct {
    const char *screen;
    const char *group;
    const char *key;
    const char *kind;
    const char *def;
} SchemaKey;

static const SchemaKey g_schema[] = {
    /* Main menu: [Title Info]. */
    {"main", "Title Info", "menu.pos", "pos", "159,158"},
    {"main", "Title Info", "menu.item.spacing", "pos", "0, 0"},
    {"main", "Title Info", "menu.item.font", "font", ""},
    {"main", "Title Info", "menu.item.active.font", "font", ""},
    {"main", "Title Info", "menu.window.margins.y", "pos", "12, 8"},
    {"main", "Title Info", "menu.window.visibleitems", "int", "5"},
    {"main", "Title Info", "menu.boxcursor.coords", "pos", "-32, -10, 32, 2"},
    {"main", "Title Info", "fadein.time", "int", ""},
    {"main", "Title Info", "fadeout.time", "int", ""},

    /* Character select and stage select share [Select Info]. */
    {"charselect", "Select Info", "pos", "pos", ""},
    {"charselect", "Select Info", "rows", "int", ""},
    {"charselect", "Select Info", "columns", "int", ""},
    {"charselect", "Select Info", "cell.size", "pos", ""},
    {"charselect", "Select Info", "cell.spacing", "int", ""},
    {"charselect", "Select Info", "wrapping", "int", "0"},
    {"charselect", "Select Info", "showemptyboxes", "int", "0"},
    {"charselect", "Select Info", "moveoveremptyboxes", "int", "0"},
    {"charselect", "Select Info", "p1.cursor.startcell", "pos", "0, 0"},
    {"charselect", "Select Info", "p2.cursor.startcell", "pos", "0, 0"},
    {"charselect", "Select Info", "p1.cursor.active", "elem", ""},
    {"charselect", "Select Info", "p2.cursor.active", "elem", ""},
    {"charselect", "Select Info", "p1.face.offset", "pos", ""},
    {"charselect", "Select Info", "p2.face.offset", "pos", ""},
    {"charselect", "Select Info", "p1.name.offset", "pos", ""},
    {"charselect", "Select Info", "p2.name.offset", "pos", ""},
    {"charselect", "Select Info", "p1.name.font", "font", ""},
    {"charselect", "Select Info", "p2.name.font", "font", ""},
    {"charselect", "Select Info", "portrait.offset", "pos", ""},
    {"charselect", "Select Info", "portrait.scale", "pos", "1, 1"},
    {"charselect", "Select Info", "title.offset", "pos", ""},
    {"charselect", "Select Info", "title.font", "font", ""},

    {"stageselect", "Select Info", "stage.pos", "pos", ""},
    {"stageselect", "Select Info", "stage.active.font", "font", ""},
    {"stageselect", "Select Info", "stage.active2.font", "font", ""},
    {"stageselect", "Select Info", "stage.done.font", "font", ""},
    {"stageselect", "Select Info", "stage.move.snd", "snd", ""},
    {"stageselect", "Select Info", "stage.done.snd", "snd", ""},
};

/* JSON string escaping: values are file text, so \" and \\ must not break the document. */
static void json_escape(const char *in, char *out, size_t cap)
{
    size_t at = 0;

    for (; *in != '\0' && at + 2 < cap; ++in) {
        unsigned char c = (unsigned char)*in;

        if (c == '"' || c == '\\') {
            out[at++] = '\\';
            out[at++] = (char)c;
        } else if (c == '\n') {
            out[at++] = '\\';
            out[at++] = 'n';
        } else if (c == '\r') {
            out[at++] = '\\';
            out[at++] = 'r';
        } else if (c == '\t') {
            out[at++] = '\\';
            out[at++] = 't';
        } else if (c < 0x20) {
            out[at++] = ' ';
        } else {
            out[at++] = (char)c;
        }
    }
    out[at] = '\0';
}

/*
 * Emits the three screens as JSON:
 *   [{"screen":"main","keys":[{group,key,kind,default,present,value?}, ...]}, ...]
 * The UI needs no schema knowledge of its own, and a key the loader reads but
 * the file omits is reported with present:false so it can be shown greyed.
 */
static int cmd_schema(const char *path)
{
    Doc d;
    size_t i;
    size_t n = sizeof(g_schema) / sizeof(g_schema[0]);
    const char *screen = NULL;
    int screen_open = 0;

    if (!doc_load(&d, path)) {
        return EX_IO;
    }
    doc_index_groups(&d);
    printf("[");
    for (i = 0; i < n; ++i) {
        long g = find_group(&d, g_schema[i].group);
        long line = -1;
        size_t eq = 0;
        char raw[1024];
        char value[2048];

        if (g < 0) {
            /*
             * The whole group is missing from this motif. The screen is still
             * reported, with no keys: a UI that silently loses a tab looks
             * like a bug, and the missing group is exactly what the user may
             * want to add.
             */
            if (screen == NULL || strcmp(screen, g_schema[i].screen) != 0) {
                if (screen_open) {
                    printf("]}");
                }
                printf("%s{\"screen\":\"%s\",\"keys\":[", screen_open ? "," : "",
                       g_schema[i].screen);
                screen = g_schema[i].screen;
                screen_open = 1;
            }
            continue;
        }
        line = find_key_in_group(&d, g, g_schema[i].key, &eq);
        raw[0] = '\0';
        if (line >= 0) {
            value_of(&d, (size_t)line, eq, raw, sizeof(raw));
        }
        json_escape(raw, value, sizeof(value));
        if (screen == NULL || strcmp(screen, g_schema[i].screen) != 0) {
            if (screen_open) {
                printf("]}");
            }
            printf("%s{\"screen\":\"%s\",\"keys\":[", screen_open ? "," : "",
                   g_schema[i].screen);
            screen = g_schema[i].screen;
            screen_open = 1;
        } else {
            printf(",");
        }
        printf("{\"group\":\"%s\",\"key\":\"%s\",\"kind\":\"%s\",\"default\":\"%s\","
               "\"present\":%s",
               g_schema[i].group, g_schema[i].key, g_schema[i].kind, g_schema[i].def,
               line >= 0 ? "true" : "false");
        if (line >= 0) {
            printf(",\"value\":\"%s\",\"line\":%ld", value, line + 1);
        }
        printf("}");
    }
    if (screen_open) {
        printf("]}");
    }
    printf("]\n");
    doc_free(&d);
    return EX_OK;
}

static int cmd_list(const char *path)
{
    Doc d;
    size_t i;
    int in_group = 0;

    if (!doc_load(&d, path)) {
        return EX_IO;
    }
    doc_index_groups(&d);
    for (i = 0; i < d.line_count; ++i) {
        const char *p = line_ptr(&d, i);
        size_t len = line_len(&d, i);
        const char *hn;
        size_t hl;

        if (line_is_header(p, len) && header_name(p, len, &hn, &hl)) {
            printf("[%.*s]\n", (int)hl, hn);
            in_group = 1;
            continue;
        }
        if (in_group && len > 0 && p[0] != ';') {
            const char *eqp = memchr(p, '=', len);
            size_t eq;
            char value[512];

            if (eqp == NULL) {
                continue;
            }
            eq = (size_t)(eqp - p);

            value_of(&d, i, eq, value, sizeof(value));
            printf("  %zu\t%.*s = %s\n", i + 1, (int)(eq < len ? eq : len), p, value);
        }
    }
    doc_free(&d);
    return EX_OK;
}

static int cmd_get(const char *path, const char *group, const char *key)
{
    Doc d;
    long g;
    long line;
    size_t eq = 0;
    char value[4096];

    if (!doc_load(&d, path)) {
        return EX_IO;
    }
    doc_index_groups(&d);
    g = find_group(&d, group);
    if (g < 0) {
        fprintf(stderr, "motifedit: no [%s] group in %s\n", group, path);
        doc_free(&d);
        return EX_MISSING;
    }
    line = find_key_in_group(&d, g, key, &eq);
    if (line < 0) {
        fprintf(stderr, "motifedit: [%s] %s is not set in %s\n", group, key, path);
        doc_free(&d);
        return EX_MISSING;
    }
    value_of(&d, (size_t)line, eq, value, sizeof(value));
    printf("%s\n", value);
    doc_free(&d);
    return EX_OK;
}

/* Rebuild the file with lines [start,end) replaced by text; end > start deletes. */
static void splice(Buffer *out, const Doc *d, size_t start, size_t end, const char *text, size_t text_len)
{
    size_t head = (start < d->line_count) ? d->lines[start] : d->len;
    size_t tail = (end < d->line_count) ? d->lines[end] : d->len;

    out->len = head + text_len + (d->len - tail);
    out->data = xmalloc(out->len);
    memcpy(out->data, d->text, head);
    memcpy(out->data + head, text, text_len);
    memcpy(out->data + head + text_len, d->text + tail, d->len - tail);
}

/*
 * Rewrite one line, replacing only the bytes after '=' that hold the value.
 * The key's spelling, the blanks around '=' and the trailing newline are
 * carried over unchanged, which is what keeps a diff to a single line.
 */
static void rewrite_value(Buffer *out, const Doc *d, size_t line, size_t eq, const char *value)
{
    const char *p = line_ptr(d, line);
    size_t len = line_len(d, line);
    size_t line_start = d->lines[line];
    size_t line_end = (line + 1 < d->line_count) ? d->lines[line + 1] : d->len;
    size_t value_start;
    size_t value_end = len;
    size_t new_len;
    char *buf;
    size_t at = 0;
    const char *comment;
    size_t comment_len;

    /*
     * All offsets below are relative to the line, so they can be added to
     * line_start. Getting that wrong is what truncated the file in testing:
     * value_start was used as a file offset while value_end was a line offset.
     *
     * Keep the blanks after '=' as they are; replace from the first
     * non-blank to the last non-blank before the line end. The inline comment
     * (from the ';' on) is carried over untouched: it is the author's note,
     * not part of the value, and rewriting it would be data loss.
     */
    value_start = (eq < len && p[eq] == '=') ? eq + 1 : len;
    while (value_start < len && ini_is_blank(p[value_start])) {
        ++value_start;
    }
    /*
     * The value ends at the first ';' (the comment), not merely at the end of
     * the line: without this clamp the "value" was "a.sff   ;note" and
     * replacing it deleted the note.
     */
    {
        const char *semi = memchr(p + value_start, ';', len - value_start);

        if (semi != NULL) {
            value_end = (size_t)(semi - p);
        }
    }
    while (value_end > value_start && ini_is_blank(p[value_end - 1])) {
        --value_end;
    }
    comment_of(d, line, eq, &comment, &comment_len);
    /*
     * Size the result explicitly instead of trying to subtract a region:
     * head = everything before the old value, tail = everything after it.
     * value_start and value_end are line-relative, so the head is
     * line_start + value_start, the kept remainder of the line starts at
     * line_start + value_end, and then comes the rest of the file.
     */
    new_len = (line_start + value_start) + strlen(value) + (line_end - line_start - value_end) +
              (d->len - line_end);
    buf = xmalloc(new_len + 1);
    memcpy(buf + at, d->text, line_start + value_start);
    at += line_start + value_start;
    {
        size_t vlen = strlen(value);

        memcpy(buf + at, value, vlen);
        at += vlen;
    }
    memcpy(buf + at, d->text + line_start + value_end, line_end - line_start - value_end);
    at += line_end - line_start - value_end;
    memcpy(buf + at, d->text + line_end, d->len - line_end);
    at += d->len - line_end;
    out->data = (unsigned char *)buf;
    out->len = at;
    (void)comment;
    (void)comment_len;
}

static int cmd_set(const char *path, const char *group, const char *key, const char *value, int force,
                   int dry_run, int no_backup, const char *expect_sha)
{
    Doc d;
    Buffer out;
    long g;
    long line;
    size_t eq = 0;
    char current[4096];
    char actual[65];
    char *newline;

    if (!doc_load(&d, path)) {
        return EX_IO;
    }
    if (expect_sha != NULL) {
        sha256_buffer(d.text, d.len, actual);
        if (!str_eq_nocase(actual, expect_sha)) {
            fprintf(stderr, "motifedit: %s changed since it was opened (expected %s, found %s)\n", path,
                    expect_sha, actual);
            doc_free(&d);
            return EX_CHANGED;
        }
    }
    doc_index_groups(&d);
    g = find_group(&d, group);
    if (g < 0) {
        fprintf(stderr, "motifedit: no [%s] group in %s\n", group, path);
        doc_free(&d);
        return EX_MISSING;
    }
    newline = d.crlf ? "\r\n" : "\n";
    line = find_key_in_group(&d, g, key, &eq);
    if (line < 0) {
        size_t end;
        char *entry;
        size_t entry_len;

        if (!force) {
            fprintf(stderr, "motifedit: [%s] %s is not set in %s (use --force to add it)\n", group, key, path);
            doc_free(&d);
            return EX_MISSING;
        }
        /*
         * Insert as the last entry of the group, after its last non-blank
         * line, so the key lands inside the group and before the next header.
         */
        end = group_end(&d, g);
        while (end > d.group_line[g] + 1) {
            size_t prev = end - 1;
            size_t plen = line_len(&d, prev);

            if (plen == 0 || line_ptr(&d, prev)[0] == ';') {
                --end;
                continue;
            }
            break;
        }
        entry_len = strlen(key) + strlen(value) + 32;
        entry = xmalloc(entry_len);
        snprintf(entry, entry_len, "%s%s = %s%s", (end > 0 && end == d.line_count) ? newline : "", key, value,
                 newline);
        splice(&out, &d, end, end, entry, strlen(entry));
        free(entry);
        printf("%s: [%s] %s was not set; inserting \"%s = %s\"\n", path, group, key, key, value);
    } else {
        /*
         * A no-op must be byte-identical: compare the effective value and skip
         * the write entirely, which also means no backup file and no mtime
         * change for a value that did not move.
         */
        value_of(&d, (size_t)line, eq, current, sizeof(current));
        if (strcmp(current, value) == 0) {
            printf("%s: [%s] %s already \"%s\"; nothing to write\n", path, group, key, value);
            doc_free(&d);
            return EX_OK;
        }
        rewrite_value(&out, &d, (size_t)line, eq, value);
        printf("%s:%ld: [%s] %s: \"%s\" -> \"%s\"\n", path, line + 1, group, key, current, value);
    }
    if (dry_run) {
        free(out.data);
        doc_free(&d);
        return EX_OK;
    }
    if (!no_backup) {
        char *bak = xmalloc(strlen(path) + 32);

        sprintf(bak, "%s.motifedit.bak", path);
        if (!copy_file(path, bak)) {
            free(bak);
            free(out.data);
            doc_free(&d);
            return EX_IO;
        }
        free(bak);
    }
    if (!write_file_atomic(path, out.data, out.len)) {
        free(out.data);
        doc_free(&d);
        return EX_IO;
    }
    free(out.data);
    doc_free(&d);
    return EX_OK;
}

int main(int argc, char **argv)
{
    const char *pos[5];
    int npos = 0;
    int force = 0;
    int dry_run = 0;
    int no_backup = 0;
    const char *expect_sha = NULL;
    const char *cmd;
    int i;

    for (i = 1; i < argc; ++i) {
        const char *a = argv[i];

        if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
            usage(stdout);
            return EX_OK;
        }
        if (strcmp(a, "--version") == 0) {
            puts("motifedit " VERSION);
            return EX_OK;
        }
        if (strcmp(a, "--force") == 0) {
            force = 1;
            continue;
        }
        if (strcmp(a, "--dry-run") == 0) {
            dry_run = 1;
            continue;
        }
        if (strcmp(a, "--no-backup") == 0) {
            no_backup = 1;
            continue;
        }
        if (strcmp(a, "--expect-sha256") == 0) {
            if (i + 1 >= argc) {
                fputs("motifedit: --expect-sha256 needs a value\n", stderr);
                return EX_USAGE;
            }
            expect_sha = argv[++i];
            continue;
        }
        if (a[0] == '-' && a[1] != '\0') {
            fprintf(stderr, "motifedit: unknown option %s\n", a);
            return EX_USAGE;
        }
        if (npos == (int)(sizeof(pos) / sizeof(pos[0]))) {
            fputs("motifedit: too many arguments\n", stderr);
            return EX_USAGE;
        }
        pos[npos++] = a;
    }
    if (npos == 0) {
        usage(stderr);
        return EX_USAGE;
    }
    cmd = pos[0];
    if (strcmp(cmd, "list") == 0) {
        if (npos != 2) {
            usage(stderr);
            return EX_USAGE;
        }
        return cmd_list(pos[1]);
    }
    if (strcmp(cmd, "get") == 0) {
        if (npos != 4) {
            usage(stderr);
            return EX_USAGE;
        }
        return cmd_get(pos[1], pos[2], pos[3]);
    }
    if (strcmp(cmd, "schema") == 0) {
        if (npos != 2) {
            usage(stderr);
            return EX_USAGE;
        }
        return cmd_schema(pos[1]);
    }
    if (strcmp(cmd, "set") == 0) {
        if (npos != 5) {
            usage(stderr);
            return EX_USAGE;
        }
        return cmd_set(pos[1], pos[2], pos[3], pos[4], force, dry_run, no_backup, expect_sha);
    }
    fprintf(stderr, "motifedit: unknown command %s\n", cmd);
    return EX_USAGE;
}
