/*
 * Background music (original module 0x46FB50-0x470C9F): [Music] settings,
 * BGM startup and shutdown, .def parameters and command queueing.
 * Port change: SDL2_mixer is the only backend; no runtime plugin registry.
 */
/* <SDL.h> comes from mugen.h, which pulls it in after glad.h. */
#define HAVE_STRUCT_TIMESPEC 1      /* the CRT's time.h already has it */
#include <pthread.h>
#include <libresample.h>

#include "mugen.h"

/* The shared BGM lock; src/bgm.h picks SDL or pthread per platform. */
#define BGM_LOCK()   BGM_MUTEX_LOCK()
#define BGM_UNLOCK() BGM_MUTEX_UNLOCK()

/* The active extension list borrows either the game settings or a literal. */
static const char *bgm_extensions;

/*
 * 0x0046FD30: [Music] settings. Port change: read only the first sdlmix entry.
 * Legacy plugin names, DLL paths, and their settings never select a decoder.
 * A missing sdlmix entry leaves the built-in mixer at its defaults.
 */
BgmSettings *BgmSettings_Load(Ini *ini)
{
    char key[0x100];
    char value[0x100];
    BgmSettings *settings = NULL;

    while (!ini->at_end) {
        if (!Ini_ReadKeyValue(ini, key, value)) {
            continue;
        }
        if (_stricmp(key, "plugin") == 0) {
            char *end;

            if (settings != NULL) {
                break;
            }
            end = strchr(value, ',');
            if (end == NULL) {
                end = value + strlen(value);
            }
            while (end > value && isspace((unsigned char)end[-1])) {
                --end;
            }
            *end = '\0';
            if (_stricmp(value, "sdlmix") == 0) {
                settings = BgmSettings_New();
                if (settings == NULL) {
                    return NULL;
                }
            }
        } else if (settings != NULL && value[0] != '\0') {
            /* The first nonempty extension override wins, as before. */
            if (_stricmp(key, "extensions") == 0) {
                if (BgmSettings_Get(settings, "extensions") != NULL) {
                    continue;
                }
                strcpy(key, "extensions");
            }
            if (!BgmSettings_Set(settings, key, value)) {
                BgmSettings_Free(settings);
                return NULL;
            }
        }
    }
    return settings;
}

/*
 * 0x00470130: 1 if ext (lower-cased) is an item of the comma-separated list.
 * Quirk: only the first occurrence of ext in list is considered ("mp3" is
 * not found in "xmp3,mp3").
 */
int Bgm_ExtensionInList(const char *ext, const char *list)
{
    char lower[0x204];
    int len = (int)strlen(ext);
    const char *p;
    int i;

    for (i = 0; ext[i] != '\0'; i++) {
        lower[i] = (char)tolower(ext[i]);
    }
    lower[len] = '\0';
    p = strstr(list, lower);
    if (p != NULL && (p == list || p[-1] == ',')) {
        char next = p[strlen(lower)];

        if (next == '\0' || next == ',') {
            return 1;
        }
    }
    return 0;
}

/* 0x00470200: plugin callback; the extension of path (after the last '.'), or NULL. */
const char *Bgm_GetExtension(const char *path)
{
    const char *ext = strrchr(path, '.');

    if (ext == NULL) {
        return NULL;
    }
    ext++;
    if (*ext == '\0') {
        return NULL;
    }
    return strpbrk(ext, "/\\:") != NULL ? NULL : ext;
}

/* 0x00470240: plugin callback; loop[0..2] = loop, loop start, loop end of info. */
void Bgm_GetLoopInfo(const BgmInfo *info, int *loop)
{
    loop[0] = info->loop;
    loop[1] = info->loop_start;
    loop[2] = info->loop_end;
}

/* 0x00470270: select the built-in mixer by extension. One-character extensions never match. */
const BgmSubsystem *Bgm_FindSubsystem(const char *path)
{
    const char *ext = Bgm_GetExtension(path);

    if (bgm_extensions == NULL || ext == NULL || strlen(ext) <= 1 ||
        !Bgm_ExtensionInList(ext, bgm_extensions)) {
        return NULL;
    }
    return &g_bgmSdlmixSubsystem;
}

/*
 * 0x00470310: initialise SDL2_mixer BGM and start the BGM thread.
 * Port change: no plugin registration or DLL loading. A legacy config with
 * no sdlmix entry uses the built-in defaults rather than losing music.
 * Volume is still clamped to 0..100 (NaN is kept).
 */
int Bgm_Init(const BgmSettings *settings, int resample_method, int resample_quality, double volume)
{
    BgmPluginConfig config;
    BgmHostCallbacks host = { Bgm_GetExtension, Bgm_GetLoopInfo, NULL };
    const char *extensions;
    int thread_error;

    if (g_bgmInitialized != 0) {
        return 1;
    }
    if (resample_method == SND_RESAMPLE_SDL) {
        MatchLog_Printf(3, "The chosen resampling method is of unacceptable quality.\n");
        return 0;
    }
    if (resample_method != SND_RESAMPLE_LIBRESAMPLE) {
        MatchLog_Printf(3, "Unrecognized resampling method: %d\n", resample_method);
        return 0;
    }
#ifdef ANDROID_PORT
    /* Android retains its fixed native codec list and ignores [Music]. */
    settings = NULL;
    Log_Printf("Android BGM: native SDL2_mixer WAV/OGG/MP3 backend\n");
#endif
    extensions = BgmSettings_Get(settings, "extensions");
    g_bgmFormat = g_sndFormat;
    g_bgmChunk = g_sndChunkSize;
    if (volume < 0.0) {
        g_bgmVolume = 0.0;
    } else if (volume > 100.0) {
        g_bgmVolume = 100.0;
    } else {
        g_bgmVolume = volume;
    }
    g_bgmGetHandle = Game_GetFrameCount;
    config.format = g_bgmFormat;
    config.settings = settings;
    if (Sdlmix_Init(&config, &host, BgmSettings_Get) != 0) {
        return 0;
    }

    resample_init(resample_quality == 0, resample_quality == 1);
    g_bgmResampler = Resampler_Create(&g_bgmFormat, g_bgmChunk, &resample_quality);
    if (g_bgmResampler == NULL) {
        MatchLog_Printf(3, "Couldn't initialize resampling.\n");
        return 0;
    }
    thread_error = BgmThread_Init(&g_bgmFormat, g_bgmChunk);
    MatchLog_Printf(9, "BGMThreadInit returned %d\n", thread_error);
    if (thread_error != 0) {
        free(g_bgmResampler->quality);
        free(g_bgmResampler);
        g_bgmResampler = NULL;
        return 0;
    }
    bgm_extensions = extensions != NULL ? extensions : Sdlmix_Extensions();
    g_bgmInitialized = 1;
    g_bgmActive = 1;
    g_bgmBackgroundMode = BGM_BG_PLAY;
    return 1;
}

/* 0x00470740: stops the BGM thread and frees the resampler (libresample stays initialised). */
void Bgm_Deinit(void)
{
    Resampler *r;
    int err;

    if (g_bgmInitialized == 0) {
        return;
    }
    err = BgmThread_Shutdown();
    if (err != 0) {
        MatchLog_Printf(3, "error code %d in deinitialization!\n", err);
    }
    bgm_extensions = NULL;
    r = g_bgmResampler;
    g_bgmInitialized = 0;
    g_bgmActive = 0;
    g_bgmVolume = 0.0;
    memset(&g_bgmFormat, 0, sizeof(g_bgmFormat));
    g_bgmChunk = 0;
    g_bgmBackgroundMode = 0;
    if (r->quality != NULL) {
        free(r->quality);
    }
    free(r);
    g_bgmResampler = NULL;
    g_bgmGetHandle = NULL;
}

/* 0x004707F0: a stream volume (percent, negative = 0) scaled by the BGM volume. */
double Bgm_ScaleVolume(double volume)
{
    return (volume < 0.0 ? 0.0 : volume) * g_bgmVolume / 100.0;
}

/* 0x00470820: sets the BGM volume (percent, not clamped here) and applies it to the playing stream. */
void Bgm_SetVolume(double volume)
{
    if (g_bgmInitialized != 0 && volume != g_bgmVolume) {
        g_bgmVolume = volume;
        Bgm_SetStreamVolume(-1.0);
    }
}

/*
 * 0x00470860: reads "<key>" and its ".volume", ".loop", ".loopstart" and
 * ".loopend" parameters from the selected group of ini (Bgm_ReadInfoKeys).
 * Quirk: key names longer than 0x4E characters are cut without a
 * terminator.
 */
int Bgm_ReadInfo(Ini *ini, const char *key, BgmInfo *info)
{
    char volume_key[0x50];
    char loop_key[0x50];
    char start_key[0x50];
    char end_key[0x50];

    _snprintf(volume_key, 0x4F, "%s.volume", key);
    _snprintf(loop_key, 0x4F, "%s.loop", key);
    _snprintf(start_key, 0x4F, "%s.loopstart", key);
    _snprintf(end_key, 0x4F, "%s.loopend", key);
    return Bgm_ReadInfoKeys(info, key, ini, volume_key, loop_key, start_key, end_key);
}

/*
 * 0x00470910: fills info from the selected group of ini: the path (key,
 * lower-cased) and the parameters, with their defaults when missing or
 * unreadable. Returns 0 (with the other fields untouched) when there is no
 * path.
 */
int Bgm_ReadInfoKeys(BgmInfo *info, const char *key, Ini *ini, const char *volume_key, const char *loop_key,
                     const char *start_key, const char *end_key)
{
    const char *v;

    info->path[0] = '\0';
    v = Ini_GetValue(ini, key);
    if (v == NULL) {
        return 0;
    }
    info->path[0] = '\0';
    strncat(info->path, v, 0x200);
    if (info->path[0] == '\0') {
        return 0;
    }
    /*
     * Fix (port change): the original lower-cased the whole path here. That
     * only ever mattered for the extension lookup, and Bgm_ExtensionInList()
     * lower-cases the extension itself, so the spelling is preserved now. On
     * a case-sensitive filesystem (Linux, Android) lower-casing made
     * "sound/StageTheme.ogg" unopenable even though the file existed. Windows
     * is unaffected either way.
     */
    v = Ini_GetValue(ini, loop_key);
    if (v == NULL || sscanf(v, "%d", &info->loop) != 1) {
        info->loop = 1;
    }
    v = Ini_GetValue(ini, start_key);
    if (v == NULL || sscanf(v, "%d", &info->loop_start) != 1) {
        info->loop_start = -1;
    }
    v = Ini_GetValue(ini, end_key);
    /*
     * Fix (port change): the original scanned "%ld" straight into
     * (long *)&info->loop_end, a 4-byte int. On a 32-bit build long is 4
     * bytes and it worked; on LP64 sscanf wrote 8 bytes over loop_end and the
     * field after it, whatever that happened to be. Scan into a long and
     * narrow, which is also what the original's intent was (it read a long).
     */
    if (v == NULL) {
        info->loop_end = -1;
    } else {
        long loop_end;
        int scanned = sscanf(v, "%ld", &loop_end);

        info->loop_end = (scanned == 1 && loop_end >= -1 && loop_end <= 0x7FFFFFFFL) ? (int)loop_end : -1;
    }
    if (info->loop_end <= info->loop_start) {
        info->loop_end = -1;
    }
    v = Ini_GetValue(ini, volume_key);
    if (v == NULL || sscanf(v, "%lf", &info->volume) != 1) {
        info->volume = 100.0;
    }
    return 1;
}

/*
 * Commands queued by the functions below carry two words of data; when only
 * the first is set, the second is whatever was on the stack (as in the
 * original).
 */

/* 0x00470A50: pauses the BGM (game pause; see BGM_STREAM_HELD). */
void Bgm_Pause(void)
{
    int data[2] = {0};   /* fix: data[1] used to be uninitialised stack */

    if (g_bgmActive == 0) {
        return;
    }
    BGM_LOCK();
    data[0] = BGM_STREAM_HELD;
    Bgm_QueueCommand(g_bgmGetHandle(), data, BGM_CMD_HOLD, 0);
    BGM_UNLOCK();
    g_bgmBackgroundChanged = 1;
}

/* 0x00470AB0: undoes Bgm_Pause. */
void Bgm_Unpause(void)
{
    int data[2] = {0};   /* fix: data[1] used to be uninitialised stack */

    if (g_bgmActive == 0) {
        return;
    }
    BGM_LOCK();
    data[0] = BGM_STREAM_HELD;
    Bgm_QueueCommand(g_bgmGetHandle(), data, BGM_CMD_UNHOLD, 0);
    BGM_UNLOCK();
    g_bgmBackgroundChanged = 1;
}

/*
 * 0x00470B10: sets the volume of the playing stream (percent of the BGM
 * volume, negative = 0); -1 re-applies the stream's own volume.
 */
void Bgm_SetStreamVolume(double volume)
{
    double scaled = (volume < 0.0 ? 0.0 : volume) * g_bgmVolume / 100.0;

    if (g_bgmActive == 0) {
        return;
    }
    BGM_LOCK();
    if (volume != -1.0) {
        volume = scaled;
    }
    Bgm_QueueCommand(g_bgmGetHandle(), (const int *)&volume, BGM_CMD_VOLUME, 0);
    BGM_UNLOCK();
    g_bgmBackgroundChanged = 1;
}

/* 0x00470BC0: loads info's BGM (stopped). Always 1. */
/*
 * Port addition: say which file the game asked for, and whether it is there.
 *
 * The original always reports success: the request is queued to the BGM thread
 * and a plugin that cannot open the file simply plays nothing, so "no music"
 * and "no music file" look identical from outside -- no log line, no error, an
 * OK from Bgm_Init. That cost a debugging round on a tree whose stage pointed
 * at sound/kfm.mid that was not in sound/. One check here names the file while
 * it is still the caller's thread; it changes no behaviour.
 */
/* The configured mixer list, formatted for the unsupported-file diagnostic. */
static void Bgm_KnownExtensions(char *buf, size_t size)
{
    const char *p;
    size_t pos = 0;

    for (p = bgm_extensions; p != NULL && *p != '\0' && pos + 1 < size; ++p) {
        if (*p == ',') {
            if (pos + 2 >= size) {
                break;
            }
            buf[pos++] = ',';
            buf[pos++] = ' ';
        } else {
            buf[pos++] = *p;
        }
    }
    buf[pos] = '\0';
}

static void Bgm_LogRequest(const BgmInfo *info, const char *what)
{
    const char *ext;
    FILE *f;

    if (info == NULL || info->path[0] == '\0') {
        return;
    }
    f = Compat_Fopen(info->path, "rb");
    if (f == NULL) {
        Log_Printf("bgm: cannot open %s\n", info->path);
        return;
    }
    fclose(f);
    /*
     * Port addition: report rejected extensions before queueing playback.
     * The active list depends on the platform and any sdlmix override.
     */
    ext = Bgm_GetExtension(info->path);
    if (Bgm_FindSubsystem(info->path) == NULL) {
        char known[0x100];

        Bgm_KnownExtensions(known, sizeof(known));
        Log_Printf("bgm: unsupported format \"%s\" for %s (SDL2_mixer: %s)\n",
                   ext != NULL ? ext : "(none)", info->path,
                   known[0] != '\0' ? known : "not initialized");
        return;
    }
    Log_Printf("bgm: %s %s\n", what, info->path);
}

int Bgm_Load(const BgmInfo *info)
{
    if (g_bgmActive == 0) {
        return 1;
    }
    Bgm_LogRequest(info, "loading");
    BGM_LOCK();
    BgmQueue_Load(g_bgmGetHandle(), info);
    BGM_UNLOCK();
    g_bgmBackgroundChanged = 1;
    return 1;
}

/* 0x00470C10: plays info's BGM (loaded unless it is already playing). Always 1. */
int Bgm_Play(const BgmInfo *info)
{
    if (g_bgmActive == 0) {
        return 1;
    }
    Bgm_LogRequest(info, "playing");
    BGM_LOCK();
    BgmQueue_Play(g_bgmGetHandle(), info);
    BGM_UNLOCK();
    g_bgmBackgroundChanged = 1;
    return 1;
}

/* 0x00470C60: stops and unloads the BGM. */
void Bgm_Stop(void)
{
    if (g_bgmActive == 0) {
        return;
    }
    BGM_LOCK();
    BgmQueue_Unload(g_bgmGetHandle());
    BGM_UNLOCK();
    g_bgmBackgroundChanged = 1;
}
