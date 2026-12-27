/*
 * The built-in SDL2_mixer music backend (original sdlmix module range
 * 0x48BA70-0x48C3DF). Port change: this is the only BGM decoder; the original
 * runtime DLL loader and standalone mpg123 adapter are no longer built.
 */
#include "mugen.h"
#include <SDL_mixer.h>

/* 0x0048ADD0: version of the built-in SDL2_mixer subsystem (1.0.0.0). */
unsigned int Bgm_BuiltinVersion(void)
{
    return 0x01000000;
}

/* 0x0048BA70: the sdlmix plugin's default extension list. */
const char *Sdlmix_Extensions(void)
{
#if defined(ANDROID_PORT)
    /*
     * Android advertises only what its SDL2_mixer was actually built with.
     * the companion build (port/android/tools/build_sdl2_companions.bat) configures it with
     * SDL2MIXER_MIDI=OFF and SDL2MIXER_MOD=OFF (OGG comes from stb_vorbis and
     * MP3 from dr_mp3), so listing tracker and MIDI extensions would send those
     * files to a decoder that is not linked in. port/android/tests/
     * test_native_sdl2.c asserts this list rejects a .mid.
     */
    return "wav,mp3,ogg,vorbis";
#else
    return "wav,mp3,ogg,vorbis,669,amf,apun,dsm,far,gdm,it,imf,mod,med,mtm,okt,s3m,stm,stx,ult,uni,xm,mid,midi";
#endif
}

/* Is ext (lower-case) the first entry of list it is found in? (strstr's first match only.) */
static int Sdlmix_InList(const char *list, const char *ext)
{
    const char *p = strstr(list, ext);

    if (p == NULL || (p != list && p[-1] != ',')) {
        return 0;
    }
    p += strlen(ext);
    return *p == '\0' || *p == ',';
}

/*
 * 0x0048BA80: the kind of music an extension is (SDLMIX_TYPE_*), from
 * fixed lists; 0 when unknown. The extension is lower-cased into a
 * 0x200-byte buffer without a length check.
 */
int Sdlmix_Classify(const char *ext)
{
    char buf[0x200];
    size_t len = strlen(ext);
    size_t i;

    for (i = 0; ext[i] != '\0'; i++) {
        buf[i] = (char)tolower(ext[i]);
    }
    buf[len] = '\0';
    if (Sdlmix_InList("mp3", buf)) {
        return SDLMIX_TYPE_MP3;
    }
    if (Sdlmix_InList("669,amf,apun,dsm,far,gdm,it,imf,mod,med,mtm,okt,s3m,stm,stx,ult,uni,xm", buf)) {
        return SDLMIX_TYPE_MOD;
    }
    if (Sdlmix_InList("mid,midi", buf)) {
        return SDLMIX_TYPE_MIDI;
    }
    if (Sdlmix_InList("wav", buf)) {
        return SDLMIX_TYPE_WAV;
    }
    if (Sdlmix_InList("ogg,vorbis", buf)) {
        return SDLMIX_TYPE_OGG;
    }
    return 0;
}

/*
 * One volume setting (percent): 100 when absent or unreadable, negative
 * values give 0. Quirk kept: sscanf's EOF result (empty setting) counts as
 * read, and the value is whatever the scratch variable held.
 */
static double Sdlmix_ReadVolume(const BgmSettings *settings, const char *key, double *scratch)
{
    const char *s = BgmSettings_Get(settings, key);
    double v;

    if (s == NULL) {
        return 100.0;
    }
    /*
     * Port fix: `sscanf(...) != 0` accepts EOF (-1) as success, so an empty
     * value -- "midivolume =" with nothing after it, which is how the shipped
     * mugen.cfg used to write these -- read an uninitialised double. Only a
     * completed conversion (== 1) is a value; anything else is the default.
     */
    v = sscanf(s, "%lf", scratch) == 1 ? *scratch : 100.0;
    if (0.0 > v) {
        v = 0.0;
    }
    return v;
}

/* 0x0048BC60: the sdlmix plugin's init: keeps the host callbacks and the mixer format, reads the volumes. */
int Sdlmix_Init(const BgmPluginConfig *config, const BgmHostCallbacks *host, BgmSettingFn get_setting)
{
    const BgmSettings *settings = config->settings;
    double scratch = 0.0;

    g_sdlmixHost = *host;
    g_sdlmixVolumes[SDLMIX_TYPE_MOD] = Sdlmix_ReadVolume(settings, "modvolume", &scratch);
    g_sdlmixVolumes[SDLMIX_TYPE_WAV] = Sdlmix_ReadVolume(settings, "wavvolume", &scratch);
    g_sdlmixVolumes[SDLMIX_TYPE_MP3] = Sdlmix_ReadVolume(settings, "mp3volume", &scratch);
    g_sdlmixVolumes[SDLMIX_TYPE_MIDI] = Sdlmix_ReadVolume(settings, "midivolume", &scratch);
    g_sdlmixVolumes[SDLMIX_TYPE_OGG] = Sdlmix_ReadVolume(settings, "oggvolume", &scratch);
    /* Port diagnostic: an empty value inherits the last parsed format's
     * scratch value (initially zero), not necessarily zero or the default.
     * Report the actual values instead of guessing whether MIDI is muted. */
    Log_Printf("bgm: volumes mod=%g wav=%g mp3=%g midi=%g ogg=%g (percent)\n",
               g_sdlmixVolumes[SDLMIX_TYPE_MOD], g_sdlmixVolumes[SDLMIX_TYPE_WAV],
               g_sdlmixVolumes[SDLMIX_TYPE_MP3], g_sdlmixVolumes[SDLMIX_TYPE_MIDI],
               g_sdlmixVolumes[SDLMIX_TYPE_OGG]);
    g_sdlmixFormat = config->format;
    return 0;
}

/* 0x0048BE70: returns 0 (the sdlmix deinit, also used elsewhere as an empty callback). */
int Stub_ReturnZero(void)
{
    return 0;
}

/* 0x0048BE80: the sdlmix instance (only one: NULL while it exists). */
void *Sdlmix_Create(void)
{
    SdlmixInstance *inst;

    if (g_sdlmixInstance != NULL) {
        return NULL;
    }
    inst = calloc(1, sizeof(SdlmixInstance));
    if (inst == NULL) {
        g_outOfMemory = 1;
    }
    g_sdlmixInstance = inst;
    return inst;
}

/* Frees inst's music and unhooks the end callback. */
static void Sdlmix_FreeMusic(SdlmixInstance *inst)
{
#ifdef ANDROID_PORT
    /* Unhook before freeing: SDL2_mixer may halt a playing stream here. */
    Mix_HookMusicFinished(NULL);
#endif
    if (inst->music != NULL) {
        Mix_FreeMusic(inst->music);
    }
    inst->ended = 0;
    inst->finished = 0;
    Mix_HookMusicFinished(NULL);
    inst->music = NULL;
}

/* 0x0048BEB0: frees the instance. */
void Sdlmix_Destroy(void *instance)
{
    SdlmixInstance *inst = instance;

    if (inst != NULL) {
        Sdlmix_FreeMusic(inst);
        free(inst);
    }
    g_sdlmixInstance = NULL;
}

/*
 * 0x0048BEF0: opens a recognized music type through SDL2_mixer, which plays
 * it itself (out stays zero: BGM_MODE_PLUGIN). Port change: WAV, MP3 and
 * Ogg Vorbis no longer require separate decoder plugins.
 */
int Sdlmix_Open(void *instance, const BgmPluginIo *io, BgmInfo *info, BgmOpenResult *out)
{
    SdlmixInstance *inst = instance;
    SDL_RWops *rw;

    memset(out, 0, sizeof(*out));
    inst->ended = 0;
    if (inst->music != NULL) {
        Sdlmix_FreeMusic(inst);
    }
    inst->type = Sdlmix_Classify(g_sdlmixHost.get_extension(info->path));
    if (inst->type == 0) {
        return 4;
    }
    rw = Stream_ToRWops((Stream *)io->handle);
    if (rw == NULL) {
        return 4;
    }
    /*
     * SDL2_mixer 2 takes a second argument saying whether the RWops is freed
     * along with the music. freesrc = 1 hands it over on success *and*
     * failure, which is what the Android port already relied on and what keeps
     * the newly accepted WAV/MP3/OGG types from leaking. The underlying Stream
     * belongs to BgmStream and outlives the decoder either way.
     */
    inst->music = Mix_LoadMUS_RW(rw, 1);
    if (inst->music == NULL) {
        /* Port addition: the original reports the refusal to the BGM thread and
         * nothing else, so a file the decoder cannot open is silence with no
         * explanation. Name it, with the decoder's own reason. */
        Log_Printf("bgm: sdlmix cannot decode %s (%s)\n", info->path, Mix_GetError());
        return 4;
    }
    /* Port fix: MUS_MID identifies a format, not its active decoder. SDL_mixer
     * can synthesize MIDI into the audio stream or use native MIDI. */
    if (Mix_GetMusicType(inst->music) == MUS_MID) {
        Log_Printf("bgm: %s is MIDI; playback uses SDL_mixer's selected MIDI backend\n", info->path);
    }
    inst->loop = info->loop;
    inst->loop_start = info->loop_start;
    inst->loop_end = info->loop_end;
    Sdlmix_SetVolume(inst, inst->volume);
    return 0;
}

/* 0x0048BFE0: the plugin's close. */
int Sdlmix_Close(void *instance)
{
    Sdlmix_FreeMusic(instance);
    return 0;
}

/* 0x0048C020: SDL_mixer's music finished hook: the end of the stream. */
void Sdlmix_OnFinished(void)
{
    SdlmixInstance *inst = g_sdlmixInstance;

    inst->ended = 1;
    if (inst->end_callback != NULL) {
        inst->end_callback(inst->end_arg);
    }
}

/* 0x0048C040: the plugin's start: plays once or looping. */
int Sdlmix_Start(void *instance)
{
    SdlmixInstance *inst = instance;

    if (inst->music == NULL) {
        return 3;
    }
    inst->finished = 0;
    Sdlmix_SetVolume(inst, inst->volume);
    /*
     * Port fix: clear "ended" *before* playback starts on every platform.
     * The desktop path armed the hook first and then reset the flag, so a
     * completion delivered in that window was lost (and "ended" stayed 0 for
     * a stream that had already finished).
     */
    inst->ended = 0;
#ifdef ANDROID_PORT
    /* SDL2_mixer: zero repeats means one playback. Report decoder failures. */
    Mix_HookMusicFinished(Sdlmix_OnFinished);
    if (Mix_PlayMusic(inst->music, inst->loop == 0 ? 0 : -1) < 0) {
        Mix_HookMusicFinished(NULL);
        return 3;
    }
#else
    /*
     * SDL2 fix (desktop SDL2 backend only): Mix_PlayMusic's second argument is
     * the number of *extra* repetitions, so 0 means play once and stop. The
     * SDL 1.2 call took the same meaning and the original passed 0; the SDL2
     * Desktop path passed 1, playing a non-looping track twice. -1 is still
     * "loop forever".
     */
    if (Mix_PlayMusic(inst->music, inst->loop == 0 ? 0 : -1) < 0) {
        /* Port addition: the result was dropped, so a track that loaded but
         * would not start was another silent no-op. */
        Log_Printf("bgm: sdlmix could not start the track (%s)\n", Mix_GetError());
        Mix_HookMusicFinished(NULL);
        return 3;
    }
    Mix_HookMusicFinished(Sdlmix_OnFinished);
#endif
#ifdef MUGEN_PS5
    Log_Printf("PS5 mixer started background music\n");
#endif
    return 0;
}

/* 0x0048C0A0: the plugin's pause. */
int Sdlmix_Pause(void *instance)
{
    Mix_PauseMusic();
    return 0;
}

/* 0x0048C0B0: the plugin's resume (a finished stream starts again). */
int Sdlmix_Resume(void *instance)
{
    SdlmixInstance *inst = instance;

    if (inst->finished) {
        Sdlmix_Start(inst);
        return 0;
    }
    Mix_ResumeMusic();
    return 0;
}

/* 0x0048C0D0: the plugin's stop. */
int Sdlmix_Stop(void *instance)
{
    SdlmixInstance *inst = instance;

    Mix_HookMusicFinished(NULL);
    Mix_HaltMusic();
    inst->finished = 0;
    inst->ended = 0;
    return 0;
}

/* 0x0048C100: back to the start. */
int Sdlmix_Rewind(void *instance)
{
    Mix_RewindMusic();
    return 0;
}

/* 0x0048C110: seeks: a pattern for tracker files, samples (at the mixer rate) for MP3 and Ogg. */
int Sdlmix_Seek(void *instance, int pos)
{
    const SdlmixInstance *inst = instance;

    switch (inst->type) {
    case SDLMIX_TYPE_MOD:
        Mix_SetMusicPosition((double)pos);
        break;
    case SDLMIX_TYPE_MP3:
        Mix_RewindMusic();
        Mix_SetMusicPosition((double)pos / g_sdlmixFormat.rate);
        break;
    case SDLMIX_TYPE_OGG:
        Mix_SetMusicPosition((double)pos / g_sdlmixFormat.rate);
        break;
    }
    return 0;
}

/* 0x0048C190: playing (or finished)? */
int Sdlmix_IsPlaying(void *instance)
{
    const SdlmixInstance *inst = instance;

    if (inst->music == NULL) {
        return 0;
    }
    if (inst->finished) {
        return 1;
    }
    return Mix_PlayingMusic() != 0;
}

/* 0x0048C1C0: paused (or finished)? */
int Sdlmix_IsPaused(void *instance)
{
    const SdlmixInstance *inst = instance;
    int r;

    if (inst->finished) {
        return 1;
    }
    r = Mix_PausedMusic();
    return r != 0 ? 1 : r;
}

/* 0x0048C1E0: the volume (percent). */
double Sdlmix_GetVolume(void *instance)
{
    const SdlmixInstance *inst = instance;

    return inst->volume;
}

/*
 * 0x0048C1F0: the plugin's set_volume: percent clamped to 0..100, scaled by
 * the volume setting of the music kind; 0 while muted. Nothing for unknown
 * kinds.
 */
int Sdlmix_SetVolume(void *instance, double volume)
{
    SdlmixInstance *inst = instance;
    int type = inst->type;

    if (type != 0) {
        int v;
        if (0.0 > volume) {
            volume = 0.0;
        } else if (!(volume < 100.0)) {
            if (volume == volume) {
                volume = 100.0;
            }
        }
        inst->volume = volume;
        v = (int)(volume / 100.0 * g_sdlmixVolumes[type] * 1.28);
        Mix_VolumeMusic(inst->muted ? 0 : v);
    }
    return 0;
}

/* 0x0048C260: the loop flag. */
int Sdlmix_GetLoopFlag(void *instance)
{
    const SdlmixInstance *inst = instance;

    return inst->loop;
}

/* 0x0048C270: sets the loop flag; 1 (refused) when it changes while music plays. */
int Sdlmix_SetLoopFlag(void *instance, int loop)
{
    SdlmixInstance *inst = instance;

    if (loop != inst->loop && Mix_PlayingMusic()) {
        return 1;
    }
    inst->loop = loop;
    return 0;
}

/* 0x0048C2A0: the loop points (not used by SDL_mixer). */
int Sdlmix_GetLoopPoints(void *instance, int *start, int *end)
{
    const SdlmixInstance *inst = instance;

    if (start != NULL) {
        *start = inst->loop_start;
    }
    if (end != NULL) {
        *end = inst->loop_end;
    }
    return 0;
}

/* 0x0048C2D0: sets the loop points. */
int Sdlmix_SetLoopPoints(void *instance, int start, int end)
{
    SdlmixInstance *inst = instance;

    inst->loop_start = start;
    inst->loop_end = end;
    return 0;
}

/* 0x0048C2F0: the plugin's read: no data, only the end of the stream (*got untouched). */
int Sdlmix_Read(void *instance, void *buf, unsigned int size, unsigned int *got, int *event)
{
    const SdlmixInstance *inst = instance;

    if (event != NULL) {
        *event = inst->ended;
    }
    return 0;
}

/* 0x0048C310: sets the function called when the music ends. */
void Sdlmix_SetEndCallback(void *instance, BgmEndFn fn, void *arg)
{
    SdlmixInstance *inst = instance;

    inst->end_callback = fn;
    inst->end_arg = arg;
}

/* 0x0048C330: the plugin's strerror. Quirk: 5 reads the word after the table. */
const char *Sdlmix_StrError(void *instance, int err)
{
    if (err < 0 || err > 5) {
        return NULL;
    }
    return ((const char *const *)g_sdlmixErrors)[err];
}

/* 0x0048C350: the plugin's set_mute. */
int Sdlmix_SetMute(void *instance, int muted)
{
    SdlmixInstance *inst = instance;

    if (muted) {
        if (inst->muted) {
            return 0;
        }
        inst->muted = 1;
    } else {
        if (!inst->muted) {
            return 0;
        }
        inst->muted = 0;
    }
    Sdlmix_SetVolume(inst, inst->volume);
    return 0;
}

/* 0x0048C3A0: muted? */
int Sdlmix_GetMute(void *instance)
{
    const SdlmixInstance *inst = instance;

    return inst->muted;
}

/* 0x0048C3B0: notes that loaded music stopped playing by itself (finished). */
int Sdlmix_Poll(void *instance)
{
    SdlmixInstance *inst = instance;

    if (inst->music != NULL && !inst->finished && !Mix_PlayingMusic()) {
        inst->finished = 1;
    }
    return 0;
}
