#ifndef MUGEN_UTIL_H
#define MUGEN_UTIL_H

/* File kinds recognised by extension (File_GetType). */
enum {
    FILETYPE_UNKNOWN = 0,
    FILETYPE_PCX = 1,
    FILETYPE_SFF = 2,
    FILETYPE_WAV = 3,
    FILETYPE_SND = 4,
    FILETYPE_MP3 = 5,
    FILETYPE_MIDI = 6,
    FILETYPE_MOD = 7,   /* mod, s3m, xm */
    FILETYPE_DA = 8,
    FILETYPE_ZIP = 9,
    FILETYPE_OGG = 10,
    FILETYPE_PNG = 11
};

/*
 * Port addition: reports a truncated Path_JoinChecked result. Defined by
 * util.c, which logs it once; declared weak so the standalone harnesses that
 * link a subset of the engine (tools/test_zss_input.c includes char.c without
 * util.c) still link. The idiom matches Folder_RestartRequested in globals.c.
 */
extern void Path_JoinTruncationWarn(const char *path, size_t cap) __attribute__((weak));

/*
 * The hook is weak, so a harness that links none of util.c resolves it to
 * NULL. Taking its address and testing it is the portable way to ask "is a
 * sink present?"; calling it unconditionally would be a jump to address 0.
 */
#define PATH_JOIN_WARN(path, cap)                                              \
    do {                                                                       \
        if (Path_JoinTruncationWarn != NULL) {                                 \
            Path_JoinTruncationWarn((path), (cap));                            \
        }                                                                      \
    } while (0)

/*
 * Port addition: the capacity-aware form of Path_Join (0x00461700).
 *
 * Header-only on purpose: character loading uses it and the standalone
 * harnesses link only the engine objects they need, so a new external
 * symbol would mean touching every one of them.
 *
 * Same result as Path_Join whenever it fits: an absolute file is copied as
 * is, otherwise dir, one separator unless dir already ends in one, and file.
 *
 * When the result would not fit, the path is truncated to fit and the
 * function returns 0. That is the legacy behaviour -- the original built the
 * same string and let it run past the buffer, and every caller went on to
 * open whatever it had -- without the overflow: the destination always ends
 * up NUL-terminated, and the caller's "did it fit?" answer is available but
 * does not have to stop the load.
 *
 * A truncation is reported once per process through Path_JoinTruncationWarn.
 * Loads continue exactly as before, but a pack whose DEF names a path too long
 * for the engine's buffer no longer resolves to a different file silently.
 */
static inline int Path_JoinChecked(const char *file, const char *dir, char *out, size_t cap)
{
    size_t dir_len, file_len, used;
    int separator;
    int fits;

    if (out == NULL || cap == 0) {
        return 0;
    }
    if (file == NULL) {
        file = "";
    }
    if (dir == NULL) {
        dir = "";
    }
    if (file[0] == '/' || file[0] == '\\' || (file[0] != '\0' && file[1] == ':')) {
        file_len = strlen(file);
        fits = file_len < cap;
        used = fits ? file_len : cap - 1;
        memcpy(out, file, used);
        out[used] = '\0';
        if (!fits) {
            PATH_JOIN_WARN(out, cap);
        }
        return fits;
    }
    dir_len = strlen(dir);
    file_len = strlen(file);
    separator = dir_len > 0 && dir[dir_len - 1] != '/' && dir[dir_len - 1] != '\\';
    {
        size_t total = dir_len + (size_t)separator + file_len;
        fits = total < cap;
        if (dir_len >= cap) {
            used = cap - 1;
            memcpy(out, dir, used);
            out[used] = '\0';
            PATH_JOIN_WARN(out, cap);
            return 0;
        }
        memcpy(out, dir, dir_len);
        used = dir_len;
        if (separator && used + 1 < cap) {
            out[used++] = '/';
        }
        if (file_len > cap - 1 - used) {
            file_len = cap - 1 - used;
        }
        memcpy(out + used, file, file_len);
        used += file_len;
        out[used] = '\0';
        if (!fits) {
            PATH_JOIN_WARN(out, cap);
        }
        return fits;
    }
}


#endif /* MUGEN_UTIL_H */
