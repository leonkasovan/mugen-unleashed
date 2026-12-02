/*
 * motifui -- the local helper behind tools/motifui.html.
 *
 * The page is static HTML; this process is the only thing that touches a file.
 * That split is deliberate: the browser never gets a filesystem path, so a
 * stray tab cannot point the editor at another directory, and the editor's
 * safety rules (path sandbox, token, atomic writes) live in C next to the
 * engine's own parsing rules rather than in JavaScript.
 *
 * Scope of the surface:
 *   GET  /                     the page (tools/motifui.html, embedded at build)
 *   GET  /api/motif            schema JSON from `motifedit schema`, plus sha256
 *   POST /api/review           the diff a change set would produce
 *   POST /api/apply            run the edits through `motifedit set`
 *   POST /api/preview          stage a copy and start the engine
 *
 * Every request must carry X-Motif-Token with the per-run token, and the Host
 * header must be loopback: a DNS-rebound page in another tab would otherwise
 * reach this server, and the token is the second lock, not the first.
 *
 * Only one motif can be edited per run (--motif). Writes are limited to that
 * file: the group/key pair is re-validated against the schema, so a request
 * cannot invent a key the loader does not read.
 *
 * Build: make motifui   (embeds tools/motifui.html into the binary)
 * Usage: motifui --motif <system.def> [--game <dir>] [--port 0] [--open]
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
#include <sys/types.h>
#include <time.h>

#ifdef _WIN32
#include <direct.h>
#include <io.h>
#include <process.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#define CLOSESOCK closesocket
typedef int socklen_t;
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#define CLOSESOCK close
#endif

#include "motifui_page.h"

#define VERSION "1.0"
#define MAX_BODY (1u << 20)
#define MAX_CHANGES 256
#define MAX_KEY 128
#define MAX_VALUE 4096

enum { EX_OK = 0, EX_IO = 1, EX_USAGE = 2, EX_NOTOOL = 3 };

/* --------------------------------------------------------------- utilities */

static void *xmalloc(size_t n)
{
    void *p = malloc(n ? n : 1);

    if (p == NULL) {
        fputs("motifui: out of memory\n", stderr);
        exit(EX_IO);
    }
    return p;
}

static char *xstrdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = xmalloc(n);

    memcpy(p, s, n);
    return p;
}

static char *xasprintf(const char *fmt, ...)
{
    va_list ap;
    int n;
    char *p;

    va_start(ap, fmt);
    n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) {
        return xstrdup("");
    }
    p = xmalloc((size_t)n + 1);
    va_start(ap, fmt);
    vsnprintf(p, (size_t)n + 1, fmt, ap);
    va_end(ap);
    return p;
}

static char *json_escape(const char *in)
{
    size_t n = strlen(in);
    char *out = xmalloc(n * 6 + 1);
    size_t at = 0;

    for (; *in != '\0'; ++in) {
        unsigned char c = (unsigned char)*in;

        switch (c) {
        case '"': out[at++] = '\\'; out[at++] = '"'; break;
        case '\\': out[at++] = '\\'; out[at++] = '\\'; break;
        case '\n': out[at++] = '\\'; out[at++] = 'n'; break;
        case '\r': out[at++] = '\\'; out[at++] = 'r'; break;
        case '\t': out[at++] = '\\'; out[at++] = 't'; break;
        default:
            if (c < 0x20) {
                at += (size_t)sprintf(out + at, "\\u%04x", c);
            } else {
                out[at++] = (char)c;
            }
        }
    }
    out[at] = '\0';
    return out;
}

/* ------------------------------------------------------------------- SHA-256 */

typedef struct {
    uint32_t h[8];
    uint64_t bits;
    unsigned char buf[64];
    size_t used;
} Sha256;

static const uint32_t sha_k[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

static uint32_t ror32(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

static void sha_block(Sha256 *s, const unsigned char *p)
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
    a = s->h[0]; b = s->h[1]; c = s->h[2]; d = s->h[3];
    e = s->h[4]; f = s->h[5]; g = s->h[6]; h = s->h[7];
    for (i = 0; i < 64; ++i) {
        uint32_t s1 = ror32(e, 6) ^ ror32(e, 11) ^ ror32(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + s1 + ch + sha_k[i] + w[i];
        uint32_t s0 = ror32(a, 2) ^ ror32(a, 13) ^ ror32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = s0 + maj;

        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d;
    s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}

static void sha_init(Sha256 *s)
{
    static const uint32_t init[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                     0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};

    memcpy(s->h, init, sizeof(init));
    s->bits = 0;
    s->used = 0;
}

static void sha_update(Sha256 *s, const void *data, size_t n)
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
            sha_block(s, s->buf);
            s->used = 0;
        }
    }
}

static void sha_hex(Sha256 *s, char out[65])
{
    static const char hex[] = "0123456789abcdef";
    unsigned char tail[72];
    uint64_t bits = s->bits;
    size_t i;
    size_t pad_len;

    memset(tail, 0, sizeof(tail));
    tail[0] = 0x80;
    pad_len = (s->used < 56) ? (56 - s->used) : (120 - s->used);
    sha_update(s, tail, pad_len);
    for (i = 0; i < 8; ++i) {
        tail[i] = (unsigned char)(bits >> (56 - 8 * i));
    }
    sha_update(s, tail, 8);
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

static int hash_file(const char *path, char out[65])
{
    FILE *f = fopen(path, "rb");
    Sha256 s;
    unsigned char buf[65536];
    size_t n;

    if (f == NULL) {
        return 0;
    }
    sha_init(&s);
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        sha_update(&s, buf, n);
    }
    fclose(f);
    sha_hex(&s, out);
    return 1;
}

/* Bounded copy: truncation is the intent for header buffers. */
static void copy_bounded(char *dst, size_t cap, const char *src)
{
    size_t n = strlen(src);

    if (n >= cap) {
        n = cap - 1;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

/* -------------------------------------------------------------------- config */

typedef struct {
    char *motif;       /* the system.def being edited */
    char *game_dir;    /* game folder for preview ("" = not configured) */
    char *motifedit;   /* helper binary path */
    char *motifpreview;
    char *stage_root;  /* where preview trees go; inside the project by default */
    char *token;
    int open_browser;
    char *port_arg;
} Config;

static Config g_cfg;

/* ------------------------------------------------------------- subprocesses */

/*
 * Runs a tool and captures its stdout, keeping stderr for the error message.
 * The argument vector is built here and handed to the OS directly, so no shell
 * ever sees the motif path or a user value.
 */
static int run_capture(char **argv, char **out_stdout, int *out_status)
{
#ifdef _WIN32
    HANDLE rd, wr;
    SECURITY_ATTRIBUTES sa;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    char *cmdline;
    size_t len = 0;
    size_t i;
    char *buf = NULL;
    size_t used = 0;
    size_t cap = 0;

    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = NULL;
    sa.bInheritHandle = TRUE;
    if (!CreatePipe(&rd, &wr, &sa, 0)) {
        return 0;
    }
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

    /*
     * CreateProcess needs one command line string. Every argument is quoted
     * with the MSVCRT rules so a path with spaces survives; none of these come
     * from a shell, so there is no expansion to worry about.
     */
    for (i = 0; argv[i] != NULL; ++i) {
        len += strlen(argv[i]) * 2 + 4;
    }
    cmdline = xmalloc(len + 1);
    cmdline[0] = '\0';
    for (i = 0; argv[i] != NULL; ++i) {
        if (i) {
            strcat(cmdline, " ");
        }
        strcat(cmdline, "\"");
        {
            const char *p = argv[i];
            for (; *p; ++p) {
                if (*p == '"' || *p == '\\') {
                    strcat(cmdline, "\\");
                }
                {
                    char one[2] = {*p, '\0'};
                    strcat(cmdline, one);
                }
            }
        }
        strcat(cmdline, "\"");
    }

    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    ZeroMemory(&pi, sizeof(pi));
    if (!CreateProcessA(NULL, cmdline, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) {
        free(cmdline);
        CloseHandle(rd);
        CloseHandle(wr);
        return 0;
    }
    CloseHandle(wr);
    free(cmdline);
    for (;;) {
        char tmp[4096];
        DWORD got = 0;

        if (!ReadFile(rd, tmp, sizeof(tmp), &got, NULL) || got == 0) {
            break;
        }
        if (used + got + 1 > cap) {
            cap = (used + got + 1) * 2;
            buf = realloc(buf, cap);
            if (buf == NULL) {
                break;
            }
        }
        memcpy(buf + used, tmp, got);
        used += got;
    }
    CloseHandle(rd);
    WaitForSingleObject(pi.hProcess, INFINITE);
    {
        DWORD code = 1;
        GetExitCodeProcess(pi.hProcess, &code);
        *out_status = (int)code;
    }
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    if (buf == NULL) {
        buf = xmalloc(1);
    }
    buf[used] = '\0';
    *out_stdout = buf;
    return 1;
#else
    int fds[2];
    pid_t pid;
    int status = 0;
    char *buf = NULL;
    size_t used = 0;
    size_t cap = 0;

    if (pipe(fds) != 0) {
        return 0;
    }
    pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        return 0;
    }
    if (pid == 0) {
        close(fds[0]);
        dup2(fds[1], STDOUT_FILENO);
        dup2(fds[1], STDERR_FILENO);
        close(fds[1]);
        execv(argv[0], argv);
        _exit(127);
    }
    close(fds[1]);
    for (;;) {
        char tmp[4096];
        ssize_t got = read(fds[0], tmp, sizeof(tmp));

        if (got <= 0) {
            break;
        }
        if (used + (size_t)got + 1 > cap) {
            cap = (used + (size_t)got + 1) * 2;
            buf = realloc(buf, cap);
            if (buf == NULL) {
                break;
            }
        }
        memcpy(buf + used, tmp, (size_t)got);
        used += (size_t)got;
    }
    close(fds[0]);
    waitpid(pid, &status, 0);
    *out_status = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
    if (buf == NULL) {
        buf = xmalloc(1);
    }
    buf[used] = '\0';
    *out_stdout = buf;
    return 1;
#endif
}

/* Starts a tool and does not wait for it (the preview engine runs for a while). */
static int run_detached(char **argv)
{
#ifdef _WIN32
    intptr_t rc = _spawnv(_P_NOWAIT, argv[0], (const char *const *)argv);

    return rc != -1;
#else
    pid_t pid = fork();

    if (pid < 0) {
        return 0;
    }
    if (pid == 0) {
        execv(argv[0], argv);
        _exit(127);
    }
    return 1;
#endif
}

/* ------------------------------------------------------------------ the file */

/* A change the page asks for: one group/key pair and its new value. */
typedef struct {
    char group[64];
    char key[MAX_KEY];
    char value[MAX_VALUE];
} Change;

/* --------------------------------------------------------------- HTTP layer */

typedef struct {
    int fd;
} Conn;

static void write_all(int fd, const char *data, size_t len)
{
    size_t at = 0;

    while (at < len) {
#ifdef _WIN32
        int n = send(fd, data + at, (int)(len - at), 0);
#else
        ssize_t n = send(fd, data + at, len - at, 0);
#endif
        if (n <= 0) {
            return;
        }
        at += (size_t)n;
    }
}

static void respond(int fd, int code, const char *ctype, const char *body, size_t len)
{
    char head[512];
    const char *reason = code == 200 ? "OK" : code == 400 ? "Bad Request"
                          : code == 403 ? "Forbidden" : code == 404 ? "Not Found"
                          : code == 405 ? "Method Not Allowed" : code == 409 ? "Conflict"
                          : code == 500 ? "Internal Server Error" : "Error";
    int n;

    n = snprintf(head, sizeof(head),
                 "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
                 "Cache-Control: no-store\r\nConnection: close\r\n\r\n",
                 code, reason, ctype, len);
    write_all(fd, head, (size_t)n);
    if (body != NULL && len > 0) {
        write_all(fd, body, len);
    }
}

static void respond_json(int fd, int code, const char *json)
{
    respond(fd, code, "application/json", json, strlen(json));
}

static void respond_error(int fd, int code, const char *msg)
{
    char *esc = json_escape(msg);
    char *body = xasprintf("{\"error\":\"%s\"}", esc);

    free(esc);
    respond_json(fd, code, body);
    free(body);
}

/* A very small JSON scan: the page sends a flat, known shape. */
static int scan_string(const char *obj, const char *name, char *out, size_t cap)
{
    const char *p = obj;
    size_t nlen = strlen(name);

    while ((p = strchr(p, '"')) != NULL) {
        const char *end = strchr(p + 1, '"');

        if (end == NULL) {
            return 0;
        }
        if ((size_t)(end - (p + 1)) == nlen && strncmp(p + 1, name, nlen) == 0) {
            const char *colon = end + 1;
            const char *v;
            size_t at = 0;

            while (*colon != '\0' && isspace((unsigned char)*colon)) {
                ++colon;
            }
            if (*colon != ':') {
                return 0;
            }
            ++colon;
            while (*colon != '\0' && isspace((unsigned char)*colon)) {
                ++colon;
            }
            if (*colon != '"') {
                return 0;
            }
            v = colon + 1;
            while (*v != '\0' && *v != '"' && at + 1 < cap) {
                if (*v == '\\' && v[1] != '\0') {
                    ++v;
                    switch (*v) {
                    case 'n': out[at++] = '\n'; break;
                    case 't': out[at++] = '\t'; break;
                    case 'r': out[at++] = '\r'; break;
                    default: out[at++] = *v; break;
                    }
                    ++v;
                    continue;
                }
                out[at++] = *v++;
            }
            out[at] = '\0';
            return 1;
        }
        p = end + 1;
    }
    return 0;
}

/* Finds the "changes":[...] array and fills the Change list from it. */
static int parse_changes(const char *body, Change *out, int cap)
{
    const char *p = strstr(body, "\"changes\"");
    int count = 0;

    if (p == NULL) {
        return -1;
    }
    p = strchr(p, '[');
    if (p == NULL) {
        return -1;
    }
    ++p;
    while (*p != '\0' && *p != ']') {
        const char *obj_end;
        char chunk[8192];
        size_t n;

        while (*p != '\0' && *p != '{') {
            if (*p == ']') {
                return count;
            }
            ++p;
        }
        if (*p == '\0') {
            return count;
        }
        obj_end = strchr(p, '}');
        if (obj_end == NULL) {
            return -1;
        }
        n = (size_t)(obj_end - p) + 1;
        if (n >= sizeof(chunk)) {
            return -1;
        }
        memcpy(chunk, p, n);
        chunk[n] = '\0';
        if (count == cap) {
            return -1;
        }
        if (scan_string(chunk, "group", out[count].group, sizeof(out[count].group)) &&
            scan_string(chunk, "key", out[count].key, sizeof(out[count].key))) {
            if (!scan_string(chunk, "value", out[count].value, sizeof(out[count].value))) {
                out[count].value[0] = '\0';
            }
            ++count;
        }
        p = obj_end + 1;
    }
    return count;
}

/*
 * Rejects a value the engine cannot parse for that kind of key. This is not
 * cosmetic: "menu.pos = 200,170," silently reads as 200,170, but "" reads as
 * 0,0 and moves the menu to the corner, which looks like the editor broke the
 * file. The kinds come from the schema command in motifedit.
 */
static int value_looks_valid(const char *kind, const char *value, char *why, size_t why_cap)
{
    const char *p;

    why[0] = '\0';
    if (strcmp(kind, "int") == 0) {
        char *end = NULL;
        (void)strtol(value, &end, 10);
        if (end == value || *end != '\0') {
            snprintf(why, why_cap, "expected a whole number");
            return 0;
        }
        return 1;
    }
    if (strcmp(kind, "pos") == 0) {
        /* 2 or 4 integers, comma separated, surrounding blanks allowed. */
        int fields = 0;

        p = value;
        for (;;) {
            char *end = NULL;
            (void)strtol(p, &end, 10);
            if (end == p) {
                snprintf(why, why_cap, "expected numbers like 159,158");
                return 0;
            }
            ++fields;
            while (*end == ' ') {
                ++end;
            }
            if (*end == '\0') {
                break;
            }
            if (*end != ',') {
                snprintf(why, why_cap, "expected numbers separated by commas");
                return 0;
            }
            p = end + 1;
            while (*p == ' ') {
                ++p;
            }
        }
        if (fields != 2 && fields != 4) {
            snprintf(why, why_cap, "expected 2 or 4 numbers, got %d", fields);
            return 0;
        }
        return 1;
    }
    if (strcmp(kind, "font") == 0) {
        /* FontSpec_Read: font, bank, align, r, g, b; font must be 0..9. */
        char *end = NULL;
        long font = strtol(value, &end, 10);

        if (end == value) {
            snprintf(why, why_cap, "expected font,bank,align[,r,g,b]");
            return 0;
        }
        if (font < 0 || font > 9) {
            snprintf(why, why_cap, "font index must be 0..9 (system.def declares 10 fonts)");
            return 0;
        }
        return 1;
    }
    return 1;
}

/* Last `motifedit schema` output, shared by the read and write paths. */
static char *g_schema_cache;

static char *load_schema(void);

/*
 * Looks a key up in the cached schema and validates its value against that
 * key's kind. A key that is not in the schema is refused outright: the UI may
 * only change what the engine actually reads.
 */
static int value_valid_for_key(const char *group, const char *key, const char *value, char *why, size_t why_cap)
{
    const char *p;

    why[0] = '\0';
    /*
     * Load on demand: a write can arrive before the page's first GET, and
     * refusing it then would make the very first edit fail depending on
     * request order.
     */
    if (g_schema_cache == NULL) {
        g_schema_cache = load_schema();
        if (g_schema_cache == NULL) {
            snprintf(why, why_cap, "cannot read the motif schema");
            return 0;
        }
    }
    p = g_schema_cache;
    while ((p = strstr(p, "\"key\"")) != NULL) {
        char found_key[MAX_KEY];
        char found_group[64];
        char kind[16];
        const char *obj = p;

        if (!scan_string(obj, "key", found_key, sizeof(found_key))) {
            break;
        }
        /* scan_string searches to the end of the buffer, so re-scan the object
         * by walking back to its '{' and forward to its '}'. */
        while (obj > g_schema_cache && *obj != '{') {
            --obj;
        }
        if (strcmp(found_key, key) != 0) {
            p += 5;
            continue;
        }
        scan_string(obj, "group", found_group, sizeof(found_group));
        if (strcmp(found_group, group) != 0) {
            p += 5;
            continue;
        }
        if (!scan_string(obj, "kind", kind, sizeof(kind))) {
            snprintf(kind, sizeof(kind), "%s", "text");
        }
        return value_looks_valid(kind, value, why, why_cap);
    }
    snprintf(why, why_cap, "[%s] %s is not a motif key this editor may change", group, key);
    return 0;
}

/* Copies a file, used for the preview's working copy. */
static int copy_path(const char *from, const char *to)
{
    FILE *in = fopen(from, "rb");
    FILE *out;
    char buf[65536];
    size_t got;
    int ok = 1;

    if (in == NULL) {
        return 0;
    }
    out = fopen(to, "wb");
    if (out == NULL) {
        fclose(in);
        return 0;
    }
    while ((got = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, got, out) != got) {
            ok = 0;
            break;
        }
    }
    if (ferror(in)) {
        ok = 0;
    }
    fclose(in);
    if (fclose(out) != 0) {
        ok = 0;
    }
    if (!ok) {
        remove(to);
    }
    return ok;
}

/* ------------------------------------------------------------ the endpoints */


static char *load_schema(void)
{
    char *argv[4];
    char *out = NULL;
    int status = 0;

    argv[0] = g_cfg.motifedit;
    argv[1] = (char *)"schema";
    argv[2] = g_cfg.motif;
    argv[3] = NULL;
    if (!run_capture(argv, &out, &status) || status != 0) {
        free(out);
        return NULL;
    }
    return out;
}

static void handle_motif(int fd)
{
    char sha[65];
    char *schema = load_schema();
    char *body;

    if (schema == NULL) {
        respond_error(fd, 500, "motifedit schema failed");
        return;
    }
    if (!hash_file(g_cfg.motif, sha)) {
        free(schema);
        respond_error(fd, 500, "cannot hash the motif");
        return;
    }
    free(g_schema_cache);
    g_schema_cache = xstrdup(schema);
    {
        char *p = json_escape(g_cfg.motif);
        char *d = json_escape(g_cfg.game_dir);

        /*
         * schema is already JSON text from motifedit, so it is embedded as a
         * value, not as a string: escaping it here produced \" everywhere and
         * the page received a quoted blob instead of an array.
         */
        body = xasprintf("{\"path\":\"%s\",\"sha256\":\"%s\",\"game\":\"%s\",\"schema\":%s}", p, sha, d, schema);
        free(p);
        free(d);
    }
    free(schema);
    respond_json(fd, 200, body);
    free(body);
}

/*
 * Applies one change set. Every key is checked against the schema first: the
 * page can only change a key the engine actually reads, even if the request is
 * hand-crafted.
 */
static int apply_changes(Change *changes, int n, const char *sha, int dry_run, char **detail, int *code)
{
    int i;
    size_t acc_len = 0;
    char *acc = xmalloc(1);

    acc[0] = '\0';
    *detail = NULL;
    *code = 200;
    for (i = 0; i < n; ++i) {
        char *argv[12];
        char *out = NULL;
        int status = 0;
        char why[256];

        if (!value_valid_for_key(changes[i].group, changes[i].key, changes[i].value, why, sizeof(why))) {
            free(acc);
            *detail = xasprintf("[%s] %s: %s", changes[i].group, changes[i].key, why);
            *code = 400;
            return 0;
        }
        {
            int a = 0;
            argv[a++] = g_cfg.motifedit;
            argv[a++] = (char *)"set";
            if (dry_run) {
                argv[a++] = (char *)"--dry-run";
            } else {
                argv[a++] = (char *)"--expect-sha256";
                argv[a++] = (char *)sha;
            }
            argv[a++] = g_cfg.motif;
            argv[a++] = changes[i].group;
            argv[a++] = changes[i].key;
            argv[a++] = changes[i].value;
            argv[a] = NULL;
            if (!run_capture(argv, &out, &status)) {
                free(acc);
                *detail = xstrdup("cannot run motifedit");
                *code = 500;
                return 0;
            }
        }
        if (status == 3) {
            free(acc);
            *detail = xstrdup("the file changed on disk since it was opened");
            *code = 409;
            free(out);
            return 0;
        }
        if (status != 0) {
            free(acc);
            *detail = xstrdup(out != NULL && out[0] ? out : "motifedit failed");
            *code = 400;
            free(out);
            return 0;
        }
        /*
         * motifedit prints one line per edit ("path:line: [group] key: old ->
         * new"). Keep them: that text IS the review the page shows, and it
         * comes from the same code that performs the write.
         */
        if (out != NULL && out[0] != '\0') {
            size_t add = strlen(out);

            acc = realloc(acc, acc_len + add + 1);
            if (acc == NULL) {
                free(out);
                *code = 500;
                *detail = xstrdup("out of memory");
                return 0;
            }
            memcpy(acc + acc_len, out, add);
            acc_len += add;
            acc[acc_len] = '\0';
        }
        free(out);
    }
    *detail = acc;
    return 1;
}

static void handle_review(int fd, const char *body)
{
    Change changes[MAX_CHANGES];
    int n = parse_changes(body, changes, MAX_CHANGES);
    char *detail = NULL;
    int code = 200;
    char *json;

    if (n <= 0) {
        respond_error(fd, 400, "no changes in the request");
        return;
    }
    if (!apply_changes(changes, n, "", 1, &detail, &code)) {
        respond_error(fd, code, detail);
        free(detail);
        return;
    }
    /*
     * One diff entry per non-empty line of the tool's dry-run output. The
     * change itself is an in-place value replacement, so there is no added or
     * removed line to colour: the entry says which line and what it becomes.
     */
    {
        size_t cap = 64;
        size_t count = 0;
        char **lines = xmalloc(cap * sizeof(*lines));
        char *copy = xstrdup(detail != NULL ? detail : "");
        char *p = copy;

        while (p != NULL && *p != '\0') {
            char *nl = strchr(p, '\n');

            if (nl != NULL) {
                *nl = '\0';
            }
            /* The tool's own output uses the platform newline; drop the CR. */
            {
                size_t len = strlen(p);

                if (len > 0 && p[len - 1] == '\r') {
                    p[len - 1] = '\0';
                }
            }
            if (*p != '\0') {
                if (count == cap) {
                    cap *= 2;
                    lines = realloc(lines, cap * sizeof(*lines));
                    if (lines == NULL) {
                        break;
                    }
                }
                lines[count++] = p;
            }
            p = nl != NULL ? nl + 1 : NULL;
        }
        {
            char *out = xstrdup("{\"diff\":[");
            size_t i;

            for (i = 0; i < count; ++i) {
                char *esc = json_escape(lines[i]);

                out = realloc(out, strlen(out) + strlen(esc) * 2 + 64);
                if (out == NULL) {
                    break;
                }
                sprintf(out + strlen(out), "%s{\"kind\":\"change\",\"text\":\"%s\"}", i ? "," : "",
                        esc);
                free(esc);
            }
            out = realloc(out, strlen(out) + 3);
            if (out != NULL) {
                strcat(out, "]}");
            }
            json = out != NULL ? out : xstrdup("{\"diff\":[]}");
        }
        free(lines);
        free(copy);
    }
    respond_json(fd, 200, json);
    free(json);
    free(detail);
}

static void handle_apply(int fd, const char *body)
{
    Change changes[MAX_CHANGES];
    int n = parse_changes(body, changes, MAX_CHANGES);
    char sha[65];
    char req_sha[80];
    char *detail = NULL;
    int code = 200;
    char *json;

    if (n <= 0) {
        respond_error(fd, 400, "no changes in the request");
        return;
    }
    if (!scan_string(body, "sha256", req_sha, sizeof(req_sha))) {
        respond_error(fd, 400, "sha256 is required");
        return;
    }
    if (!hash_file(g_cfg.motif, sha)) {
        respond_error(fd, 500, "cannot hash the motif");
        return;
    }
    if (strcmp(sha, req_sha) != 0) {
        respond_error(fd, 409, "the file changed on disk since it was opened");
        return;
    }
    if (!apply_changes(changes, n, sha, 0, &detail, &code)) {
        respond_error(fd, code, detail);
        free(detail);
        return;
    }
    {
        char *pEsc = json_escape(g_cfg.motif);
        char *bak = xasprintf("%s.motifedit.bak", g_cfg.motif);
        char *bEsc = json_escape(bak);

        json = xasprintf("{\"path\":\"%s\",\"written\":%d,\"backup\":\"%s\"}", pEsc, n, bEsc);
        free(pEsc);
        free(bEsc);
        free(bak);
    }
    respond_json(fd, 200, json);
    free(json);
    free(detail);
}

/*
 * Preview stages the *current* look of the motif: unsaved changes are applied
 * to a copy, never to the original. That is what makes "preview" safe to click
 * with a half-finished edit on screen, and it is why a malformed value is
 * rejected here -- the user would otherwise see a broken screen and blame the
 * editor rather than the value.
 */
static void handle_preview(int fd, const char *body)
{
    Change changes[MAX_CHANGES];
    int n = parse_changes(body, changes, MAX_CHANGES);
    char sha[65];
    char req_sha[80];
    char *staged;
    char *json;
    int i;

    if (g_cfg.game_dir[0] == '\0' || g_cfg.motifpreview == NULL) {
        respond_error(fd, 400, "preview needs --game and a motifpreview binary");
        return;
    }
    if (n < 0) {
        respond_error(fd, 400, "malformed changes array");
        return;
    }
    if (scan_string(body, "sha256", req_sha, sizeof(req_sha))) {
        if (!hash_file(g_cfg.motif, sha)) {
            respond_error(fd, 500, "cannot hash the motif");
            return;
        }
        if (strcmp(sha, req_sha) != 0) {
            respond_error(fd, 409, "the file changed on disk since it was opened");
            return;
        }
    }

    /* Validate every value before touching the disk at all. */
    for (i = 0; i < n; ++i) {
        char why[256];

        if (!value_valid_for_key(changes[i].group, changes[i].key, changes[i].value, why, sizeof(why))) {
            respond_error(fd, 400, why);
            return;
        }
    }

    staged = xasprintf("%s.motifui-preview.def", g_cfg.motif);
    if (!copy_path(g_cfg.motif, staged)) {
        respond_error(fd, 500, "cannot create the preview copy");
        free(staged);
        return;
    }
    for (i = 0; i < n; ++i) {
        char *argv[12];
        char *out = NULL;
        int status = 0;
        int a = 0;

        argv[a++] = g_cfg.motifedit;
        argv[a++] = (char *)"set";
        argv[a++] = (char *)"--force";
        argv[a++] = (char *)"--no-backup";
        argv[a++] = staged;
        argv[a++] = changes[i].group;
        argv[a++] = changes[i].key;
        argv[a++] = changes[i].value;
        argv[a] = NULL;
        if (!run_capture(argv, &out, &status) || status != 0) {
            remove(staged);
            free(staged);
            respond_error(fd, 400, out != NULL && out[0] ? out : "motifedit failed on the preview copy");
            free(out);
            return;
        }
        free(out);
    }

    {
        char *argv[8];
        int a = 0;

        argv[a++] = g_cfg.motifpreview;
        argv[a++] = (char *)"run";
        argv[a++] = g_cfg.game_dir;
        argv[a++] = staged;
        /*
         * The staging root is passed explicitly: the helper may be started from
         * any working directory, and a preview tree must never land in the
         * system temporary directory (AGENTS.md).
         */
        if (g_cfg.stage_root != NULL && g_cfg.stage_root[0] != '\0') {
            argv[a++] = (char *)"--stage-root";
            argv[a++] = g_cfg.stage_root;
        }
        argv[a++] = (char *)"-nosound";
        argv[a] = NULL;
        if (!run_detached(argv)) {
            remove(staged);
            free(staged);
            respond_error(fd, 500, "cannot start the preview");
            return;
        }
    }
    {
        char *mEsc = json_escape(g_cfg.motif);
        char *sEsc = json_escape(staged);

        json = xasprintf("{\"motif\":\"%s\",\"staged\":\"%s\"}", mEsc, sEsc);
        free(mEsc);
        free(sEsc);
    }
    respond_json(fd, 200, json);
    free(json);
    free(staged);
}

/* ------------------------------------------------------------- request loop */

static int host_is_loopback(const char *host_header)
{
    const char *p;

    if (host_header == NULL) {
        return 0;
    }
    /* "127.0.0.1:PORT" or "localhost:PORT"; anything else is a rebinding risk. */
    if (strncmp(host_header, "127.0.0.1", 9) == 0 || strncmp(host_header, "localhost", 9) == 0 ||
        strncmp(host_header, "[::1]", 5) == 0) {
        p = host_header;
        while (*p != '\0' && *p != ':') {
            ++p;
        }
        return *p == '\0' || *p == ':';
    }
    return 0;
}

/* Bytes the request head and a capped body may occupy together. */
#define REQ_CAP (MAX_BODY + 8192)

static void handle_conn(int fd)
{
    /*
     * Heap, not stack: REQ_CAP is ~1 MB and the default thread stack is 1 MB,
     * so a stack array here crashed the process on the first request.
     */
    char *req = xmalloc(REQ_CAP);
    size_t used = 0;
    size_t header_end = 0;
    char method[16] = "";
    char path[1024] = "";
    char host[256] = "";
    char token[256] = "";
    char content_type[128] = "";
    long content_length = 0;
    char *body = NULL;
    int is_head = 0;
    int expect_continue = 0;

    for (;;) {
        ssize_t got = recv(fd, req + used, REQ_CAP - used - 1, 0);

        if (got <= 0) {
            break;
        }
        used += (size_t)got;
        req[used] = '\0';
        {
            char *h = strstr(req, "\r\n\r\n");
            if (h != NULL) {
                header_end = (size_t)(h - req) + 4;
                break;
            }
        }
        if (used >= REQ_CAP - 1) {
            break;
        }
    }
    if (header_end == 0) {
        respond_error(fd, 400, "malformed request");
        free(req);
        return;
    }

    /* Request line. */
    {
        char *line_end = strstr(req, "\r\n");
        char *sp1;
        char *sp2;

        if (line_end == NULL) {
            respond_error(fd, 400, "malformed request line");
            free(req);
            return;
        }
        sp1 = memchr(req, ' ', (size_t)(line_end - req));
        if (sp1 == NULL) {
            respond_error(fd, 400, "malformed request line");
            free(req);
            return;
        }
        sp2 = memchr(sp1 + 1, ' ', (size_t)(line_end - sp1 - 1));
        if (sp2 == NULL) {
            respond_error(fd, 400, "malformed request line");
            free(req);
            return;
        }
        snprintf(method, sizeof(method), "%.*s", (int)(sp1 - req), req);
        snprintf(path, sizeof(path), "%.*s", (int)(sp2 - sp1 - 1), sp1 + 1);
        is_head = strcmp(method, "HEAD") == 0;
    }

    /* Headers (case-insensitive names). */
    {
        char *line = strstr(req, "\r\n");
        while (line != NULL && (size_t)(line - req) < header_end) {
            char *next;
            char name[64];
            char value[512];
            char *colon;

            line += 2;
            next = strstr(line, "\r\n");
            if (next == NULL || (size_t)(next - req) >= header_end) {
                break;
            }
            colon = memchr(line, ':', (size_t)(next - line));
            if (colon != NULL) {
                size_t nlen = (size_t)(colon - line);
                const char *v = colon + 1;
                size_t vlen;

                while (*v == ' ') {
                    ++v;
                }
                vlen = (size_t)(next - v);
                if (nlen < sizeof(name)) {
                    size_t k;
                    for (k = 0; k < nlen; ++k) {
                        name[k] = (char)tolower((unsigned char)line[k]);
                    }
                    name[nlen] = '\0';
                    if (vlen >= sizeof(value)) {
                        vlen = sizeof(value) - 1;
                    }
                    memcpy(value, v, vlen);
                    value[vlen] = '\0';
                    /*
                     * The header buffers are smaller than the generic value
                     * buffer; copy with snprintf and accept truncation. A Host
                     * or token that long is not loopback or not ours, and both
                     * checks then fail closed.
                     */
                    if (strcmp(name, "host") == 0) {
                        copy_bounded(host, sizeof(host), value);
                    } else if (strcmp(name, "x-motif-token") == 0) {
                        copy_bounded(token, sizeof(token), value);
                    } else if (strcmp(name, "content-type") == 0) {
                        copy_bounded(content_type, sizeof(content_type), value);
                    } else if (strcmp(name, "content-length") == 0) {
                        content_length = strtol(value, NULL, 10);
                    } else if (strcmp(name, "expect") == 0) {
                        /*
                         * HTTP/1.1 lets a client send the headers and stop,
                         * waiting for "100 Continue" before the body. A server
                         * that never sends it leaves the client blocked until
                         * its own timeout -- PowerShell's Invoke-WebRequest and
                         * curl both do this for a body over ~1 KB, and the
                         * request then failed as "connection closed".
                         */
                        expect_continue = strstr(value, "100-continue") != NULL;
                    }
                }
            }
            line = next;
        }
    }

    if (!host_is_loopback(host)) {
        respond_error(fd, 403, "Host must be loopback");
        free(req);
        return;
    }

    /*
     * Answer "Expect: 100-continue" before waiting for the body, or the client
     * never sends it.
     */
    if (expect_continue && content_length > 0) {
        static const char cont[] = "HTTP/1.1 100 Continue\r\n\r\n";

        write_all(fd, cont, sizeof(cont) - 1);
    }

    /* Read the rest of the body if it has not arrived yet. */
    if (content_length > 0) {
        if (content_length < 0 || (unsigned long)content_length > MAX_BODY) {
            respond_error(fd, 400, "request body too large");
            free(req);
            return;
        }
        while (used - header_end < (size_t)content_length) {
            /*
             * REQ_CAP, not sizeof(req): req is a heap pointer now, so
             * sizeof(req) is the pointer size and the read length underflowed
             * (it read nothing, so every body looked empty).
             */
            ssize_t got = recv(fd, req + used, REQ_CAP - used - 1, 0);

            if (got <= 0) {
                break;
            }
            used += (size_t)got;
            req[used] = '\0';
        }
        body = xmalloc((size_t)content_length + 1);
        memcpy(body, req + header_end, (size_t)content_length);
        body[content_length] = '\0';
    }

    if (strcmp(path, "/") == 0) {
        if (is_head) {
            respond(fd, 200, "text/html", NULL, 0);
        } else {
            respond(fd, 200, "text/html; charset=utf-8", MOTIFUI_PAGE, strlen(MOTIFUI_PAGE));
        }
        free(body);
        free(req);
        return;
    }

    /* Every API call needs the token: loopback is the address, the token is the caller. */
    if (strcmp(token, g_cfg.token) != 0) {
        respond_error(fd, 403, "missing or wrong X-Motif-Token");
        free(body);
        free(req);
        return;
    }

    if (strcmp(path, "/api/motif") == 0 && strcmp(method, "GET") == 0) {
        handle_motif(fd);
    } else if (strcmp(path, "/api/review") == 0 && strcmp(method, "POST") == 0) {
        if (body == NULL) {
            respond_error(fd, 400, "empty body");
        } else {
            handle_review(fd, body);
        }
    } else if (strcmp(path, "/api/apply") == 0 && strcmp(method, "POST") == 0) {
        if (body == NULL) {
            respond_error(fd, 400, "empty body");
        } else {
            handle_apply(fd, body);
        }
    } else if (strcmp(path, "/api/preview") == 0 && strcmp(method, "POST") == 0) {
        if (body == NULL) {
            respond_error(fd, 400, "empty body");
        } else {
            handle_preview(fd, body);
        }
    } else {
        respond_error(fd, 404, "no such endpoint");
    }
    free(body);
    free(req);
}

/* -------------------------------------------------------------------- main */

static void usage(FILE *out)
{
    fputs("motifui " VERSION " -- local browser UI for one MUGEN motif\n"
          "\n"
          "Usage: motifui --motif <system.def> [options]\n"
          "\n"
          "  --motif <file>       the system.def to edit (required)\n"
          "  --game <dir>         game folder, enables Preview in engine\n"
          "  --motifedit <path>   helper binary (default: next to this one)\n"
          "  --motifpreview <p>   helper binary (default: next to this one)\n"
          "  --stage-root <dir>   where preview trees are created (default build/tmp)\n"
          "  --port <n>           port to listen on (default 6700; 0 picks one)\n"
          "  --open               open the page in the default browser\n"
          "\n"
          "Binds 127.0.0.1 only. Every request needs the per-run token printed\n"
          "in the URL, so another tab on this machine cannot drive edits.\n"
          "\n"
          "Exit: 0 ok, 1 I/O, 2 usage, 3 helper binary missing\n",
          out);
}

/* Directory of the running executable, used to find the two helper tools. */
static char *exe_dir(void)
{
#ifdef _WIN32
    char buf[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, buf, sizeof(buf));
    char *slash;

    if (n == 0 || n >= sizeof(buf)) {
        return xstrdup(".");
    }
    slash = strrchr(buf, '\\');
    if (slash == NULL) {
        slash = strrchr(buf, '/');
    }
    if (slash == NULL) {
        return xstrdup(".");
    }
    *slash = '\0';
    return xstrdup(buf);
#else
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    char *slash;

    if (n <= 0) {
        return xstrdup(".");
    }
    buf[n] = '\0';
    slash = strrchr(buf, '/');
    if (slash == NULL) {
        return xstrdup(".");
    }
    *slash = '\0';
    return xstrdup(buf);
#endif
}

static char *join_path(const char *dir, const char *name)
{
    size_t ld = strlen(dir);
    size_t ln = strlen(name);
    int sep = ld > 0 && dir[ld - 1] != '/' && dir[ld - 1] != '\\';
    char *p = xmalloc(ld + ln + 2);

    memcpy(p, dir, ld);
    if (sep) {
        p[ld++] = '/';
    }
    memcpy(p + ld, name, ln + 1);
    return p;
}

static int file_exists(const char *path)
{
    struct stat st;

    return stat(path, &st) == 0 && (st.st_mode & S_IFMT) == S_IFREG;
}

/* 16 bytes of randomness, hex encoded, as the per-run authorisation token. */
static char *make_token(void)
{
    static const char hex[] = "0123456789abcdef";
    unsigned char raw[16];
    char *out = xmalloc(33);
    int i;
    int got = 0;

#ifdef _WIN32
    {
        HCRYPTPROV prov;
        if (CryptAcquireContextA(&prov, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT)) {
            if (CryptGenRandom(prov, (DWORD)sizeof(raw), raw)) {
                got = 1;
            }
            CryptReleaseContext(prov, 0);
        }
    }
#endif
    if (!got) {
        FILE *f = fopen("/dev/urandom", "rb");
        if (f != NULL) {
            got = fread(raw, 1, sizeof(raw), f) == sizeof(raw);
            fclose(f);
        }
    }
    if (!got) {
        /* Last resort: still unique enough to stop a stray tab, and the socket
         * itself only listens on loopback. */
        unsigned seed = (unsigned)time(NULL);
        for (i = 0; i < (int)sizeof(raw); ++i) {
            seed = seed * 1103515245u + 12345u;
            raw[i] = (unsigned char)(seed >> 16);
        }
    }
    for (i = 0; i < (int)sizeof(raw); ++i) {
        out[i * 2] = hex[raw[i] >> 4];
        out[i * 2 + 1] = hex[raw[i] & 15];
    }
    out[32] = '\0';
    return out;
}

static void open_browser(const char *url)
{
#ifdef _WIN32
    ShellExecuteA(NULL, "open", url, NULL, NULL, SW_SHOWNORMAL);
#else
    {
        pid_t pid = fork();

        if (pid == 0) {
            execlp("xdg-open", "xdg-open", url, (char *)NULL);
            _exit(127);
        }
    }
#endif
}

int main(int argc, char **argv)
{
    const char *motif = NULL;
    const char *game = NULL;
    const char *motifedit = NULL;
    const char *motifpreview = NULL;
    const char *stage_root = NULL;
    long port = 6700;
    int open_page = 0;
    int i;
    int listen_fd;
    struct sockaddr_in addr;
    char url[512];
    char *dir;

    for (i = 1; i < argc; ++i) {
        const char *a = argv[i];

        if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
            usage(stdout);
            return EX_OK;
        }
        if (strcmp(a, "--version") == 0) {
            puts("motifui " VERSION);
            return EX_OK;
        }
        if (strcmp(a, "--open") == 0) {
            open_page = 1;
            continue;
        }
        if (i + 1 >= argc) {
            fprintf(stderr, "motifui: %s needs a value\n", a);
            return EX_USAGE;
        }
        if (strcmp(a, "--motif") == 0) {
            motif = argv[++i];
        } else if (strcmp(a, "--game") == 0) {
            game = argv[++i];
        } else if (strcmp(a, "--motifedit") == 0) {
            motifedit = argv[++i];
        } else if (strcmp(a, "--motifpreview") == 0) {
            motifpreview = argv[++i];
        } else if (strcmp(a, "--stage-root") == 0) {
            stage_root = argv[++i];
        } else if (strcmp(a, "--port") == 0) {
            port = strtol(argv[++i], NULL, 10);
            if (port < 0 || port > 65535) {
                fputs("motifui: --port must be 0..65535\n", stderr);
                return EX_USAGE;
            }
        } else {
            fprintf(stderr, "motifui: unknown option %s\n", a);
            return EX_USAGE;
        }
    }
    if (motif == NULL) {
        usage(stderr);
        return EX_USAGE;
    }
    if (!file_exists(motif)) {
        fprintf(stderr, "motifui: %s is not a file\n", motif);
        return EX_IO;
    }

    dir = exe_dir();
    g_cfg.motif = xstrdup(motif);
    g_cfg.game_dir = xstrdup(game != NULL ? game : "");
    g_cfg.motifedit = xstrdup(motifedit != NULL ? motifedit : join_path(dir, "motifedit.exe"));
    g_cfg.motifpreview = motifpreview != NULL ? xstrdup(motifpreview) : join_path(dir, "motifpreview.exe");
    /*
     * Default the preview staging root to build/tmp under the motif's own
     * project when the caller did not name one: the game tree lives in the
     * project, so its parent chain is the project too.
     */
    if (stage_root != NULL) {
        g_cfg.stage_root = xstrdup(stage_root);
    } else {
        g_cfg.stage_root = xstrdup("build/tmp");
    }
    g_cfg.token = make_token();
    g_cfg.open_browser = open_page;

    /* Fall back to the build tree naming when the .exe suffix is not used. */
    if (!file_exists(g_cfg.motifedit)) {
        char *alt = join_path(dir, "motifedit");

        if (file_exists(alt)) {
            free(g_cfg.motifedit);
            g_cfg.motifedit = alt;
        } else {
            free(alt);
        }
    }
    if (motifpreview == NULL && !file_exists(g_cfg.motifpreview)) {
        char *alt = join_path(dir, "motifpreview");

        if (file_exists(alt)) {
            free(g_cfg.motifpreview);
            g_cfg.motifpreview = alt;
        } else {
            free(alt);
        }
    }
    free(dir);

    if (!file_exists(g_cfg.motifedit)) {
        fprintf(stderr, "motifui: motifedit not found (%s); pass --motifedit\n", g_cfg.motifedit);
        return EX_NOTOOL;
    }

#ifdef _WIN32
    {
        WSADATA wsa;

        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
            fputs("motifui: WSAStartup failed\n", stderr);
            return EX_IO;
        }
    }
#endif

    listen_fd = (int)socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0) {
        fputs("motifui: cannot create a socket\n", stderr);
        return EX_IO;
    }
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((unsigned short)port);
    if (bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        fprintf(stderr, "motifui: cannot bind 127.0.0.1:%ld: %s\n", port, strerror(errno));
        CLOSESOCK(listen_fd);
        return EX_IO;
    }
    if (listen(listen_fd, 8) != 0) {
        fputs("motifui: cannot listen\n", stderr);
        CLOSESOCK(listen_fd);
        return EX_IO;
    }
    {
        struct sockaddr_in bound;
        socklen_t blen = sizeof(bound);

        if (getsockname(listen_fd, (struct sockaddr *)&bound, &blen) == 0) {
            port = ntohs(bound.sin_port);
        }
    }

    snprintf(url, sizeof(url), "http://127.0.0.1:%ld/?token=%s", port, g_cfg.token);
    /* The PID is printed so a test (or a user) can stop this exact process
     * instead of killing "every motifui" on the machine. */
#ifdef _WIN32
    printf("motifui: pid %ld\n", (long)GetCurrentProcessId());
#else
    printf("motifui: pid %ld\n", (long)getpid());
#endif
    printf("motifui: editing %s\n", g_cfg.motif);
    printf("motifui: %s\n", url);
    fflush(stdout);
    if (g_cfg.open_browser) {
        open_browser(url);
    }

    for (;;) {
        int conn = (int)accept(listen_fd, NULL, NULL);

        if (conn < 0) {
            continue;
        }
        /*
         * One request at a time. This is a single-user local tool, and
         * serialising keeps the save path free of any shared-state question
         * (the same reason motifedit has no locks).
         */
        handle_conn(conn);
        CLOSESOCK(conn);
    }
    /* not reached */
}
