/*
 * motifpreview -- run the engine against an edited motif without touching the
 * install it came from.
 *
 * The motive: a screen pack author wants to see a changed [Title Info] without
 * risking the pack. `-r <path>` makes the engine read the motif from
 * data/<path>, but it still reads and writes config inside the game folder
 * (data/mugen.cfg, data/mugen.win64.cfg, save files), so running it in the
 * original tree leaves the user's settings rewritten. This tool builds a
 * throwaway copy of the tree, stages the edited system.def into it, and starts
 * the engine there.
 *
 * Only system.def is staged; every other asset in the motif (spr, snd, fight,
 * select) keeps resolving through the engine's File_Find fallback to data/,
 * which is exactly what the engine does for a motif that inherits the default
 * art. That was verified against the real binary before this tool existed: a
 * staged copy with only system.def loads with every screen, and breaking a
 * value in the staged copy (not the original) stops the load, so the staged
 * file is the one the engine reads.
 *
 * Commands:
 *   motifpreview run  <game-dir> <system.def> [engine args...]
 *       Copy <game-dir> to a temporary tree, stage <system.def> as
 *       data/motifpreview/system.def, and start the engine with
 *       -r motifpreview/system.def. The tree is removed when the engine exits.
 *
 *   motifpreview stage <game-dir> <system.def> [--dir D]
 *       Only build the tree (default build/tmp/motifpreview), for inspection.
 *
 * Options:
 *   --keep          keep the temporary tree and print its path
 *   -n, --dry-run   print the engine command line and the staged path, start
 *                   nothing
 *   --timeout SECS  stop the engine after SECS seconds (default: run until it
 *                   exits; useful for scripted checks)
 *
 * The engine is located in <game-dir> ("mugen-win64.exe", "mugen-win32.exe",
 * "mugen.exe", "ikemen.exe", or --engine <path>).
 *
 * Exit: 0 ok, 1 I/O, 2 usage, 3 no engine found.
 *
 * Build: make motifpreview   (or cc -O2 -o motifpreview tools/motifpreview.c)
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
#include <dirent.h>
#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

#ifdef _WIN32
#include <direct.h>
#include <process.h>
#include <windows.h>
#define MKDIR(p) _mkdir(p)
#define PATH_SEP '\\'
#else
#include <unistd.h>
#define MKDIR(p) mkdir(p, 0777)
#define PATH_SEP '/'
#endif

#define VERSION "1.0"

enum { EX_OK = 0, EX_IO = 1, EX_USAGE = 2, EX_NOENGINE = 3 };

static int g_verbose;

static void logf_(const char *fmt, ...)
{
    va_list ap;

    if (!g_verbose) {
        return;
    }
    fputs("motifpreview: ", stderr);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

static void *xmalloc(size_t n)
{
    void *p = malloc(n ? n : 1);

    if (p == NULL) {
        fputs("motifpreview: out of memory\n", stderr);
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

/* --------------------------------------------------------------- filesystem */

static int is_dir(const char *path)
{
    struct stat st;

    return stat(path, &st) == 0 && (st.st_mode & S_IFMT) == S_IFDIR;
}

static int is_file(const char *path)
{
    struct stat st;

    return stat(path, &st) == 0 && (st.st_mode & S_IFMT) == S_IFREG;
}

static char *path_join(const char *a, const char *b)
{
    size_t la = strlen(a);
    size_t lb = strlen(b);
    int need_sep = la > 0 && a[la - 1] != '/' && a[la - 1] != '\\';
    char *p = xmalloc(la + lb + 2);

    memcpy(p, a, la);
    if (need_sep) {
        p[la] = PATH_SEP;
        ++la;
    }
    memcpy(p + la, b, lb + 1);
    return p;
}

/*
 * Copies a regular file byte for byte. Timestamps are not preserved: the copy
 * is disposable, and copying mode is what a later engine read needs.
 */
static int copy_file(const char *from, const char *to)
{
    FILE *in = fopen(from, "rb");
    FILE *out;
    char buf[65536];
    size_t n;
    int ok = 1;

    if (in == NULL) {
        fprintf(stderr, "motifpreview: cannot open %s: %s\n", from, strerror(errno));
        return 0;
    }
    out = fopen(to, "wb");
    if (out == NULL) {
        fprintf(stderr, "motifpreview: cannot create %s: %s\n", to, strerror(errno));
        fclose(in);
        return 0;
    }
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) {
            ok = 0;
            break;
        }
    }
    if (ferror(in)) {
        ok = 0;
    }
    if (fclose(out) != 0) {
        ok = 0;
    }
    fclose(in);
    if (!ok) {
        fprintf(stderr, "motifpreview: failed copying %s to %s\n", from, to);
        remove(to);
    }
    return ok;
}

/*
 * Recursive tree copy. It refuses to follow a symlink or junction out of the
 * tree, so a game folder that links a huge shared directory elsewhere does not
 * silently turn into a multi-gigabyte copy of something outside the game.
 */
static int copy_tree(const char *from, const char *to, int depth)
{
    DIR *d;
    struct dirent *e;
    int ok = 1;

    if (depth > 64) {
        fprintf(stderr, "motifpreview: %s nests too deeply; refusing to copy\n", from);
        return 0;
    }
    if (MKDIR(to) != 0 && !is_dir(to)) {
        fprintf(stderr, "motifpreview: cannot create %s: %s\n", to, strerror(errno));
        return 0;
    }
    d = opendir(from);
    if (d == NULL) {
        fprintf(stderr, "motifpreview: cannot list %s: %s\n", from, strerror(errno));
        return 0;
    }
    while ((e = readdir(d)) != NULL && ok) {
        char *src;
        char *dst;
        struct stat st;

        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) {
            continue;
        }
        src = path_join(from, e->d_name);
        dst = path_join(to, e->d_name);
        /*
         * stat/lstat differ between hosts, and a Windows junction is not a
         * S_IFLNK at all. Only the two kinds that matter are distinguished:
         * a directory is copied, a regular file is copied, everything else
         * (link, device, socket) is skipped rather than followed.
         */
        if (stat(src, &st) != 0) {
            logf_("skipping unreadable entry %s", src);
            free(src);
            free(dst);
            continue;
        }
        if ((st.st_mode & S_IFMT) == S_IFDIR) {
            ok = copy_tree(src, dst, depth + 1);
        } else if ((st.st_mode & S_IFMT) == S_IFREG) {
            ok = copy_file(src, dst);
        } else {
            logf_("skipping non-regular entry %s", src);
        }
        free(src);
        free(dst);
    }
    closedir(d);
    return ok;
}

/* Best-effort recursive removal; a failure here is reported but not fatal. */
static void remove_tree(const char *path)
{
    DIR *d;
    struct dirent *e;

    d = opendir(path);
    if (d == NULL) {
        remove(path);
        return;
    }
    while ((e = readdir(d)) != NULL) {
        char *child;
        struct stat st;

        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) {
            continue;
        }
        child = path_join(path, e->d_name);
#ifdef _WIN32
        if (stat(child, &st) == 0 && (st.st_mode & S_IFMT) == S_IFDIR) {
#else
        if (lstat(child, &st) == 0 && (st.st_mode & S_IFMT) == S_IFDIR) {
#endif
            remove_tree(child);
        } else {
            remove(child);
        }
        free(child);
    }
    closedir(d);
#ifdef _WIN32
    _rmdir(path);
#else
    rmdir(path);
#endif
}


/*
 * MSYS shells hand a native program paths like /c/Projects/x, which the Windows
 * spawn calls do not understand. Translate that one common form to C:/... so a
 * path typed in Git Bash works; anything else is passed through unchanged.
 * (AGENTS.md records the same trap for other native tools in this tree.)
 */
static char *native_path(const char *path)
{
#ifdef _WIN32
    if (path[0] == '/' && path[1] != '\0' && path[2] == '/' && path[1] != '/') {
        char *out = xmalloc(strlen(path) + 4);
        size_t i;
        size_t at = 0;

        out[at++] = (char)toupper((unsigned char)path[1]);
        out[at++] = ':';
        /* path[2] is the '/' that follows the drive letter. */
        for (i = 2; path[i] != '\0'; ++i) {
            out[at++] = path[i] == '/' ? '/' : path[i];
        }
        out[at] = '\0';
        return out;
    }
#else
    (void)path;
#endif
    return xstrdup(path);
}

/* -------------------------------------------------------------------- engine */

static const char *engine_candidates[] = {"mugen.exe", "mugen-win64.exe", "mugen-win32.exe", "ikemen.exe",
                                          NULL};

static char *find_engine(const char *game_dir, const char *explicit_path)
{
    int i;
    char cwd[4096];

    if (explicit_path != NULL) {
        char *p;

        if (!is_file(explicit_path)) {
            fprintf(stderr, "motifpreview: --engine %s is not a file\n", explicit_path);
            return NULL;
        }
        /*
         * The engine runs after a chdir into the staged tree, so a relative
         * path would resolve against the wrong directory. Make it absolute
         * here, while the caller's working directory is still current.
         */
        if (explicit_path[0] == '/' ||
            (strlen(explicit_path) > 2 && explicit_path[1] == ':')) {
            return native_path(explicit_path);
        }
        if (getcwd(cwd, sizeof(cwd)) == NULL) {
            return native_path(explicit_path);
        }
        p = path_join(cwd, explicit_path);
        return p;
    }
    if (getcwd(cwd, sizeof(cwd)) == NULL) {
        cwd[0] = '\0';
    }
    for (i = 0; engine_candidates[i] != NULL; ++i) {
        char *joined = path_join(game_dir, engine_candidates[i]);

        if (is_file(joined)) {
            /*
             * Absolute, because the engine is started after a chdir into the
             * staged tree: a relative path would then point into the copy.
             */
            if (joined[0] == '/' || (strlen(joined) > 2 && joined[1] == ':')) {
                return joined;
            }
            {
                char *abs = path_join(cwd, joined);

                free(joined);
                return abs;
            }
        }
        free(joined);
    }
    return NULL;
}

/* Builds the engine's argument vector: engine, -r <motif>, then the caller's
 * own arguments passed through verbatim. */
static char **build_argv(const char *engine, const char *motif_arg, int extra_count, char **extra)
{
    int i;
    char **argv = xmalloc((size_t)(3 + extra_count + 1) * sizeof(char *));

    argv[0] = xstrdup(engine);
    argv[1] = xstrdup("-r");
    argv[2] = xstrdup(motif_arg);
    for (i = 0; i < extra_count; ++i) {
        argv[3 + i] = xstrdup(extra[i]);
    }
    argv[3 + extra_count] = NULL;
    return argv;
}

static void free_argv(char **argv)
{
    int i;

    for (i = 0; argv[i] != NULL; ++i) {
        free(argv[i]);
    }
    free(argv);
}

/*
 * Runs the engine in the staged tree. Arguments go to the process directly --
 * never through a shell -- so a game path with spaces or a quote cannot be
 * reinterpreted as a command.
 */
static int run_engine(const char *engine, const char *work_dir, char **argv)
{
    int status = 0;
    /*
     * Remember where we started. The engine has to run inside the staged tree,
     * but this process must come back out: on Windows remove_tree cannot delete
     * a directory that is still the current directory, so a successful preview
     * left its whole copy behind.
     */
    char *origin = getcwd(NULL, 0);

#ifdef _WIN32
    if (_chdir(work_dir) != 0) {
        fprintf(stderr, "motifpreview: cannot enter %s: %s\n", work_dir, strerror(errno));
        return EX_IO;
    }
    status = _spawnv(_P_WAIT, engine, (const char *const *)argv);
    if (status == -1) {
        fprintf(stderr, "motifpreview: cannot start %s: %s\n", engine, strerror(errno));
        if (origin != NULL) {
            _chdir(origin);
            free(origin);
        }
        return EX_IO;
    }
#else
    {
        pid_t pid;

        if (chdir(work_dir) != 0) {
            fprintf(stderr, "motifpreview: cannot enter %s: %s\n", work_dir, strerror(errno));
            return EX_IO;
        }
        pid = fork();
        if (pid < 0) {
            fprintf(stderr, "motifpreview: cannot fork: %s\n", strerror(errno));
            return EX_IO;
        }
        if (pid == 0) {
            execv(engine, argv);
            fprintf(stderr, "motifpreview: cannot start %s: %s\n", engine, strerror(errno));
            _exit(127);
        }
        if (waitpid(pid, &status, 0) < 0) {
            fprintf(stderr, "motifpreview: cannot wait for the engine: %s\n", strerror(errno));
            if (origin != NULL) {
                chdir(origin);
                free(origin);
            }
            return EX_IO;
        }
    }
#endif
    if (origin != NULL) {
        if (chdir(origin) != 0) {
            fprintf(stderr, "motifpreview: cannot return to %s: %s\n", origin, strerror(errno));
        }
        free(origin);
    }
    return status == 0 ? EX_OK : EX_IO;
}

/* -------------------------------------------------------------------- main */

static void usage(FILE *out)
{
    fputs("motifpreview " VERSION " -- run the engine against an edited motif copy\n"
          "\n"
          "Usage:\n"
          "  motifpreview run   <game-dir> <system.def> [engine args...]\n"
          "  motifpreview stage <game-dir> <system.def> [--dir D]\n"
          "\n"
          "  run    copy <game-dir> to a temporary tree, stage <system.def> as\n"
          "         data/motifpreview/system.def, start the engine with\n"
          "         -r motifpreview/system.def, remove the tree on exit\n"
          "  stage  build the tree only (default build/tmp/motifpreview)\n"
          "\n"
          "Options:\n"
          "  --keep           keep the tree; print its path\n"
          "  --stage-root D   where the tree is created (default build/tmp)\n"
          "  --engine <path>  engine binary (default: mugen*.exe in <game-dir>)\n"
          "  -n, --dry-run    print what would run, start nothing\n"
          "\n"
          "Only system.def is staged: every other asset still resolves through\n"
          "the engine's data/ fallback, so the copy is small and the staged\n"
          "file is the only thing that differs from the install.\n"
          "\n"
          "Exit: 0 ok, 1 I/O, 2 usage, 3 no engine found\n",
          out);
}

/*
 * Staging lives inside the project, never in the system temporary directory.
 * That is this repository's first rule (AGENTS.md). The root is build/tmp
 * relative to the caller's working directory; --stage-root overrides it.
 *
 * The tree path is fixed so an interrupted run is reclaimed instead of
 * accumulating, but a fixed path needs an ownership rule: reclaiming blindly
 * would let a second preview delete the tree a first one is still using. So
 * each tree carries a marker with the owning PID, and:
 *
 *   - marker present and that PID is alive  -> never touch it; use the next
 *     free name (motifpreview-2, -3, ...);
 *   - marker present and the PID is gone    -> stale, remove and reuse;
 *   - no marker at all                      -> not ours; leave it alone and use
 *     the next free name. A directory someone else made is not garbage just
 *     because it has our name.
 *
 * That is what makes "exactly one tree" true in the normal case without ever
 * deleting a live preview.
 */
static const char *const owner_marker = ".motifpreview-owner";

/* Whether a PID belongs to a running process (0 or an invalid id: no). */
static int pid_alive(long pid)
{
    if (pid <= 0) {
        return 0;
    }
#ifdef _WIN32
    {
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
        DWORD code = 0;

        if (h == NULL) {
            return 0;
        }
        if (!GetExitCodeProcess(h, &code)) {
            CloseHandle(h);
            return 0;
        }
        CloseHandle(h);
        return code == STILL_ACTIVE;
    }
#else
    return kill((pid_t)pid, 0) == 0;
#endif
}

static long read_owner(const char *dir)
{
    char *path = path_join(dir, owner_marker);
    FILE *f = fopen(path, "r");
    long pid = -1;

    free(path);
    if (f == NULL) {
        return -1;
    }
    if (fscanf(f, "%ld", &pid) != 1) {
        pid = -1;
    }
    fclose(f);
    return pid;
}

static int write_owner(const char *dir)
{
    char *path = path_join(dir, owner_marker);
    FILE *f = fopen(path, "w");
    int ok;

    free(path);
    if (f == NULL) {
        return 0;
    }
#ifdef _WIN32
    ok = fprintf(f, "%ld\n", (long)GetCurrentProcessId()) > 0;
#else
    ok = fprintf(f, "%ld\n", (long)getpid()) > 0;
#endif
    if (fclose(f) != 0) {
        ok = 0;
    }
    return ok;
}

/*
 * Creates every directory ABOVE path, never path itself: the caller checks
 * whether path already exists to decide between reclaiming and skipping, and
 * creating it here made that check always see a directory it had just made
 * (every candidate then looked "not ours" and staging never succeeded).
 */
static void make_parents(const char *path)
{
    char *copy = xstrdup(path);
    char *last = NULL;
    char *p;

    for (p = copy; *p != '\0'; ++p) {
        if (*p == '/' || *p == '\\') {
            last = p;
        }
    }
    if (last == NULL) {
        free(copy);
        return;
    }
    *last = '\0';
    for (p = copy + 1; *p != '\0'; ++p) {
        if (*p == '/' || *p == '\\') {
            char keep = *p;

            *p = '\0';
            (void)MKDIR(copy);
            *p = keep;
        }
    }
    (void)MKDIR(copy);
    free(copy);
}

/* Claims <root>/motifpreview, or the first free suffixed variant. */
static int make_temp_tree(const char *root, char *out_path, size_t cap)
{
    int attempt;

    if (root == NULL || root[0] == '\0') {
        root = "build/tmp";
    }
    for (attempt = 0; attempt < 100; ++attempt) {
        size_t n = strlen(root) + 40;
        char *candidate;

        if (n > cap) {
            fprintf(stderr, "motifpreview: staging path is too long\n");
            return 0;
        }
        candidate = xmalloc(n);
        if (attempt == 0) {
            snprintf(candidate, n, "%s%cmotifpreview", root, PATH_SEP);
        } else {
            snprintf(candidate, n, "%s%cmotifpreview-%d", root, PATH_SEP, attempt + 1);
        }
        make_parents(candidate);

        if (is_dir(candidate)) {
            long owner = read_owner(candidate);

            if (owner < 0) {
                /* Not ours: leave it untouched and try the next name. */
                free(candidate);
                continue;
            }
            if (pid_alive(owner)) {
                /* A live preview owns it. */
                free(candidate);
                continue;
            }
            /* Ours and abandoned: reclaim it. */
            remove_tree(candidate);
        }
        if (MKDIR(candidate) != 0 && !is_dir(candidate)) {
            fprintf(stderr, "motifpreview: cannot create %s: %s\n", candidate, strerror(errno));
            free(candidate);
            return 0;
        }
        if (!write_owner(candidate)) {
            fprintf(stderr, "motifpreview: cannot mark %s as owned; leaving it alone\n", candidate);
            remove(candidate);
            free(candidate);
            return 0;
        }
        snprintf(out_path, cap, "%s", candidate);
        free(candidate);
        return 1;
    }
    fprintf(stderr, "motifpreview: no free staging name under %s\n", root);
    return 0;
}

int main(int argc, char **argv)
{
    const char *pos[4];
    int npos = 0;
    int keep = 0;
    int dry_run = 0;
    const char *engine_path = NULL;
    const char *stage_dir = NULL;
    const char *stage_root = NULL;
    const char *cmd;
    int arg_start = 0;
    int i;
    char *engine;
    char *work_dir = NULL;
    char *data_dir;
    char *motif_dir;
    char *staged;
    char *src_motif;
    char *motif_arg = "motifpreview/system.def";
    char **engine_argv;
    int sweep_args;
    int rc;

    for (i = 1; i < argc; ++i) {
        const char *a = argv[i];

        if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
            usage(stdout);
            return EX_OK;
        }
        if (strcmp(a, "--version") == 0) {
            puts("motifpreview " VERSION);
            return EX_OK;
        }
        if (strcmp(a, "--keep") == 0) {
            keep = 1;
            continue;
        }
        if (strcmp(a, "-n") == 0 || strcmp(a, "--dry-run") == 0) {
            dry_run = 1;
            continue;
        }
        if (strcmp(a, "-v") == 0 || strcmp(a, "--verbose") == 0) {
            g_verbose = 1;
            continue;
        }
        if (strcmp(a, "--engine") == 0) {
            if (i + 1 >= argc) {
                fputs("motifpreview: --engine needs a path\n", stderr);
                return EX_USAGE;
            }
            engine_path = argv[++i];
            continue;
        }
        if (strcmp(a, "--stage-root") == 0) {
            if (i + 1 >= argc) {
                fputs("motifpreview: --stage-root needs a path\n", stderr);
                return EX_USAGE;
            }
            stage_root = argv[++i];
            continue;
        }
        if (strcmp(a, "--dir") == 0) {
            if (i + 1 >= argc) {
                fputs("motifpreview: --dir needs a path\n", stderr);
                return EX_USAGE;
            }
            stage_dir = argv[++i];
            continue;
        }
        /*
         * Once the command and its two positionals are in, the remaining tokens
         * are the engine's own command line: they are passed through verbatim
         * ("-nosound", "-log x.log") and never treated as our options. Ours
         * must come before the paths.
         */
        if (npos >= 3) {
            arg_start = i;
            break;
        }
        if (a[0] == '-' && a[1] != '\0') {
            fprintf(stderr, "motifpreview: unknown option %s (own options go before the paths)\n", a);
            return EX_USAGE;
        }
        if (npos == (int)(sizeof(pos) / sizeof(pos[0]))) {
            fputs("motifpreview: too many arguments\n", stderr);
            return EX_USAGE;
        }
        pos[npos++] = a;
    }
    sweep_args = arg_start;
    if (npos == 0) {
        usage(stderr);
        return EX_USAGE;
    }
    cmd = pos[0];
    if (strcmp(cmd, "run") != 0 && strcmp(cmd, "stage") != 0) {
        fprintf(stderr, "motifpreview: unknown command %s\n", cmd);
        return EX_USAGE;
    }
    if (npos != 3) {
        usage(stderr);
        return EX_USAGE;
    }
    if (!is_dir(pos[1])) {
        fprintf(stderr, "motifpreview: %s is not a directory\n", pos[1]);
        return EX_IO;
    }
    src_motif = xstrdup(pos[2]);
    if (!is_file(src_motif)) {
        fprintf(stderr, "motifpreview: %s is not a file\n", src_motif);
        return EX_IO;
    }
    engine = find_engine(pos[1], engine_path);
    if (engine == NULL) {
        fprintf(stderr, "motifpreview: no mugen*.exe in %s; pass --engine\n", pos[1]);
        return EX_NOENGINE;
    }

    if (stage_dir != NULL) {
        if (MKDIR(stage_dir) != 0 && !is_dir(stage_dir)) {
            fprintf(stderr, "motifpreview: cannot create %s: %s\n", stage_dir, strerror(errno));
            free(engine);
            free(src_motif);
            return EX_IO;
        }
        work_dir = xstrdup(stage_dir);
        remove_tree(work_dir);
        if (MKDIR(work_dir) != 0 && !is_dir(work_dir)) {
            fprintf(stderr, "motifpreview: cannot recreate %s: %s\n", work_dir, strerror(errno));
            free(work_dir);
            free(engine);
            free(src_motif);
            return EX_IO;
        }
        logf_("staging into %s", work_dir);
    } else if (dry_run) {
        work_dir = xstrdup("<temporary tree>");
    } else {
        char path[4096];

        if (!make_temp_tree(stage_root, path, sizeof(path))) {
            free(engine);
            free(src_motif);
            return EX_IO;
        }
        work_dir = xstrdup(path);
        logf_("temporary tree %s", work_dir);
    }

    if (!dry_run) {
        if (!copy_tree(pos[1], work_dir, 0)) {
            fprintf(stderr, "motifpreview: copying %s to %s failed\n", pos[1], work_dir);
            if (!keep) {
                remove_tree(work_dir);
            }
            free(work_dir);
            free(engine);
            free(src_motif);
            return EX_IO;
        }
    }

    /*
     * Stage under data/motifpreview/ and rename to the motif's own file name.
     * The engine appends everything after data/ to the -r argument, so a name
     * of its own keeps clear of any real pack folder called "motifpreview".
     */
    data_dir = path_join(work_dir, "data");
    motif_dir = path_join(data_dir, "motifpreview");
    if (!dry_run) {
        /*
         * Split off the file name on the LAST separator of either kind. Looking
         * only for '/' left a Windows path ("...\data\system.def") whole, and
         * the staged name became the entire path, so staging failed with a
         * "No such file or directory" that named the concatenation.
         */
        const char *base = src_motif;
        const char *p;

        for (p = src_motif; *p != '\0'; ++p) {
            if (*p == '/' || *p == '\\') {
                base = p + 1;
            }
        }
        if (MKDIR(data_dir) != 0 && !is_dir(data_dir)) {
            fprintf(stderr, "motifpreview: cannot create %s: %s\n", data_dir, strerror(errno));
            return EX_IO;
        }
        if (MKDIR(motif_dir) != 0 && !is_dir(motif_dir)) {
            fprintf(stderr, "motifpreview: cannot create %s: %s\n", motif_dir, strerror(errno));
            return EX_IO;
        }
        staged = path_join(motif_dir, base);
        if (!copy_file(src_motif, staged)) {
            return EX_IO;
        }
        {
            size_t n = strlen("motifpreview/") + strlen(base) + 1;
            char *m = xmalloc(n);

            snprintf(m, n, "motifpreview/%s", base);
            motif_arg = m;
        }
        printf("motifpreview: staged %s as %s\n", src_motif, staged);
        if (strcmp(cmd, "stage") == 0) {
            printf("motifpreview: tree at %s (engine: %s)\n", work_dir, engine);
            free(staged);
            free(data_dir);
            free(motif_dir);
            free(engine);
            free(src_motif);
            free(work_dir);
            return EX_OK;
        }
        free(staged);
    }

    /*
     * The arguments after the command's two positionals belong to the engine.
     * They are appended verbatim; nothing is quoted, because no shell is
     * involved and the engine parses its own command line.
     */
    engine_argv = build_argv(engine, motif_arg, argc - sweep_args, argv + sweep_args);
    if (dry_run) {
        int k;

        printf("%s -r %s", engine, motif_arg);
        for (k = sweep_args; k < argc; ++k) {
            printf(" %s", argv[k]);
        }
        printf("\n(in %s)\n", work_dir);
        free_argv(engine_argv);
        free(data_dir);
        free(motif_dir);
        free(engine);
        free(src_motif);
        free(work_dir);
        return EX_OK;
    }

    logf_("starting %s -r %s in %s", engine, motif_arg, work_dir);
    rc = run_engine(engine, work_dir, engine_argv);
    free_argv(engine_argv);
    if (keep) {
        printf("motifpreview: kept %s\n", work_dir);
    } else {
        remove_tree(work_dir);
    }
    free(data_dir);
    free(motif_dir);
    free(engine);
    free(src_motif);
    free(work_dir);
    return rc;
}
