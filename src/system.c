/*
 * Start-up and shutdown of the whole program (original module
 * 0x41A500-0x41E46F): SDL, game variables, configuration, timer, input,
 * sound, BGM, video, fonts, options, motif, Lua and console; the input key
 * tables, the fight.def loader and the window focus handlers.
 */
#define WIN32_LEAN_AND_MEAN
#ifdef _WIN32
#include <windows.h>
#endif
#ifdef _WIN32
#include <mmsystem.h>
#endif
#ifdef _WIN32
#include <shlobj.h>
#endif
/* <SDL.h> comes from mugen.h, which pulls it in after glad.h. */
#include <SDL_mixer.h>
/* SDL_syswm.h gives access to the native window handle, used only by the
 * Win32 code paths. On Linux it pulls in <X11/Xlib.h>, which defines
 * "typedef XID Font" -- colliding with the engine's own Font typedef in
 * src/font.h. Not needed there, so not included. */
#ifdef _WIN32
#include <SDL_syswm.h>
#endif
#include <SDL_ttf.h>
#define HAVE_STRUCT_TIMESPEC 1      /* the CRT's time.h already has it */
#include <pthread.h>

#include "mugen.h"
#ifdef MUGEN_PS5
#include "load_profile.h"
#endif
#ifdef MUGEN_PS5
#include "storage.h"
#endif
#include "configembed.h"
#include "sprite_shader.h"

#define WINDOW_ICON_ID 101     /* icon resource in mugen.exe */

/* 0x0041A500: gives the SDL window the program icon. */
void System_SetWindowIcon(void)
{
    /*
     * Windows-desktop only. `_WIN32` alone is the host's answer, and a host
     * probe of the Android configuration is still built by a Windows compiler;
     * the Android target itself has no _WIN32 and no PE resources, so excluding
     * it here makes the probe describe the real build instead of a hybrid.
     */
#if defined(_WIN32) && !defined(ANDROID_PORT)
    HMODULE module = GetModuleHandleA(NULL);
    HWND window;
    HICON icon;
    window = (HWND)Sdl2_GetWindowHandle();
    icon = LoadIconA(module, MAKEINTRESOURCEA(WINDOW_ICON_ID));
    if (icon != NULL) {
        /* SetClassLongPtr is the pointer-aware spelling on both ABIs:
         * SetClassLong truncates the HICON on 64-bit Windows (and GCL_HICON
         * is not defined for the 64-bit API, which uses GCLP_HICON). */
        SetClassLongPtrA(window, GCLP_HICON, (LONG_PTR)icon);
    }
#else
    /*
     * The icon comes from resource 101 of mugen.exe, which a Linux build does
     * not have. SDL 1.2 has SDL_WM_SetIcon, which needs an SDL_Surface built
     * from the icon's pixels; there is no portable way to read a PE resource
     * here, so the window simply keeps the default icon. The original's
     * behaviour is "set the icon if the resource exists", so having none is the
     * same path its code already takes on failure.
     */
    (void)WINDOW_ICON_ID;
#endif
}

/* 0x0041E260: g_onActivate callback. */
void System_OnActivate(int gained)
{
    if (gained) {
        System_OnFocusGained(gained);
    } else {
        System_OnFocusLost(gained);
    }
}

/*
 * 0x0041AE10: creates the debug console. mugen.cfg is parsed and dropped
 * again (nothing is read from it), then the console visibility is toggled.
 */
int Console_Init(void)
{
    Stream *s;
    Ini *ini;

    if (!Console_Create()) {
        Error_Printf("Could not init console\n");
        return 0;
    }
    s = Stream_OpenFile("data/mugen.cfg", "rt");
    if (s != NULL) {
        ini = Ini_Parse(s, INI_MODE_READ);
        Stream_Close(s);
        if (ini != NULL) {
            Ini_Free(ini);
            if (g_console != NULL) {
                g_console->lua_mode = g_console->lua_mode == 0;
            }
            return 1;
        }
    }
    Error_Printf("Can't open %s\n", "data/mugen.cfg");
    return 0;
}

/* Makes the start-up directory end in exactly one '/' (a trailing '\\' is dropped). */
static void System_NormalizeCwd(char *cwd)
{
    if (cwd[(int)strlen(cwd) - 1] == '\\') {
        cwd[(int)strlen(cwd) - 1] = '\0';
    }
    if (cwd[(int)strlen(cwd) - 1] != '/') {
        strcat(cwd, "/");
    }
}

/* 0x0041A560: any failure ends in Error_Exit (or exit(1) before the error clipboard exists). */
void System_Init(void)
{
    CmdLineArgs *args = g_cmdline;
#ifdef _WIN32
    /* Only the SHGetFolderPathA branch below needs this buffer. */
    char fonts[0x200] = { 0 };
#endif
    GameVars *g;
    int mode;
    int requested;

#ifndef ANDROID_PORT
    /* SDL2 handles lock-key state natively. */
#endif
#if defined(MUGEN_VITA_GL) || defined(ANDROID_PORT)
#if defined(MUGEN_VITA)
    /* Port change: our own main replaces SDL2main. */
    SDL_SetMainReady();
#endif
    /*
     * PS Vita port (port/psvita): initialise video on its own.
     *
     * SDL 1.2's SDL_Init walks its subsystems in a fixed order -- TIMER, AUDIO,
     * VIDEO, CDROM, JOYSTICK -- and returns -1 at the first failure. Audio is
     * therefore a hard prerequisite for video: if SDL_AudioInit fails, video is
     * never initialised at all, and the first symptom is Sdl2_SetVideoMode
     * failing with "Can't change video mode" -- which is precisely what this
     * port hit, and it looks like a graphics bug when it is an audio one.
     *
     * The engine ignores SDL_Init's return value (the original did too), so the
     * failure was silent. Video is mandatory and audio is not, so they are
     * requested separately and an audio failure is only logged; Sound_Init
     * deals with audio not working further down.
     */
    if (SDL_Init(SDL_INIT_TIMER | SDL_INIT_VIDEO | SDL_INIT_JOYSTICK) < 0) {
        Log_Printf("SDL video init failed: %s\n", SDL_GetError());
    }
    if (SDL_Init(SDL_INIT_AUDIO) < 0) {
        Log_Printf("SDL audio init failed (video is unaffected): %s\n", SDL_GetError());
    }
#else
    /* Port fix: preserve the startup request, but expose a failed optional
     * subsystem instead of making its rollback look like zero input devices. */
#ifdef MUGEN_PS5
    if (SDL_Init(SDL_INIT_TIMER | SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) < 0) {
        Log_Printf("PS5 SDL initialization failed: %s\n", SDL_GetError());
        exit(EXIT_FAILURE);
    }
    if (!args->nosound && SDL_InitSubSystem(SDL_INIT_AUDIO) < 0) {
        Log_Printf("PS5 SDL audio initialization failed: %s\n", SDL_GetError());
    }
#else
    if (SDL_Init(0xFFFF) < 0) Log_Printf("SDL startup initialization failed: %s\n", SDL_GetError());
#endif
#endif
    g_libraryError = LIBERR_NONE;
    g_unused505200 = 0;
    g_libraryErrorText[0] = '\0';
#ifndef ANDROID_PORT
    Sdl2_SetWindowTitle("M.U.G.E.N");
#endif
    System_SetWindowIcon();

    Log_Printf("Allocating game variables\n");
    g = calloc(1, sizeof(GameVars));
    if (g == NULL) {
        g_outOfMemory = 1;
        printf("Can't allocate game variables.\n\n");
        exit(1);
    }
    g_game = g;
    g->error_text = TextRing_Create(0x400, 32);
    g = g_game;
    if (g->error_text == NULL) {
        printf("Can't allocate error clipboard.\n\n");
        exit(1);
    }
#ifdef MUGEN_PS5
    /* The startup code has already verified the mounted asset path. Native
     * title file access does not depend on the process working directory. */
    snprintf(g->cwd, sizeof(g->cwd), "%s/", MugenPs5_AssetRoot);
    Log_Printf("PS5 asset directory: %s\n", g->cwd);
#else
    if (_getcwd(g->cwd, sizeof(g->cwd)) != NULL) {
        System_NormalizeCwd(g_game->cwd);
    }
#endif
    g = g_game;
    if (args->game_dir[0] != '\0') {
        g->game_dir[0] = '\0';
        /* Port fix: respect the destination capacity; these are adjacent
         * fields and an oversized strncat can reach the source itself. */
        Str_Append(g->game_dir, g->cwd, sizeof(g->game_dir));
        if (_chdir(args->game_dir) != 0) {
            Error_Printf("Could not change to gamedir %s\n", args->game_dir);
            Error_Exit();
        }
    }

    /*
     * Port addition: the configurations are embedded in the executable. Write
     * the ones the tree is missing before Config_Load opens them, so a tree (or
     * an install/, APK or VPK payload) needs no config copied in by hand. An
     * existing file is never touched.
     */
    Config_Embedded_Extract();
    Log_Printf("Reading configuration file...");
    if (!Config_Load()) {
        Error_Printf("Error reading %s\n", "data/mugen.cfg");
        Error_Exit();
    }
    Log_Printf("OK\n");
    g = g_game;
    if (args->nomusic) {
        g->bgm_disabled = 1;
    }
    if (args->log_enabled) {
        FILE *fp;
        g->match_log = 1;
        strcpy(g->match_log_file, args->log_file);
        fp = fopen(g->match_log_file, "wt");     /* truncate */
        if (fp != NULL) {
            fclose(fp);
        }
        g = g_game;
    }
    memcpy(g->override_ai, args->ai, 19 * sizeof(int));    /* ai..power and the 3 ints after */
    g->speedtest = args->speedtest;
    g->stresstest = args->stresstest;
    g->nojoy = args->nojoy;
    g->match_seed_arg = args->match_seed_arg;
    g->session_seed_arg = args->session_seed;
    g->quick_vs = args->player[1][0] != '\0';

    Log_Printf("Initializing timer...");
    if (!g_timerInitialized) {
        Timer_Init();
    }
    if (g_timerPerformance) {
        Log_Printf("performance timer enabled...");
    }
    Log_Printf("frequency %lli...", g_timerFrequency);
    Log_Printf("OK\n");

    Log_Printf("Initializing keyboard...");
    Keyboard_Init();
    Log_Printf("configuring...");
    g_unused5044D8 = 2;
    g_keyboardQueueWrite = 0;
    g_keyboardQueueRead = 0;
    g_keyboardKeepRepeat = 0;
    g_keyboardNoReleases = 0;
    g_unused503468 = 1;
    Log_Printf("OK\n");

    Log_Printf("Initializing input engine...");
    Input_Init();
    if (!Events_Init()) {
        Error_Fatal("Can't init input\n");
    }
    Log_Printf("OK\n");

    Log_Printf("Initializing sound...");
    if (args->nosound) {
        g_game->sound_enabled = 0;
        g_sndActive = 0;
        Log_Printf("sound is disabled\n");
    }
    g = g_game;
    if (g->sound_enabled) {
        if (!Sound_Init(g->buffer_size, g->channels, g->bit_depth, g->wav_channels, g->sample_rate,
                        g->sfx_resample_method, g->sfx_resample_quality)) {
            g_game->sound_enabled = 0;
            g_sndActive = 0;
            Log_Printf("Could not initialize sound mixer.\n");
        } else {
            g_sndActive = 1;
            Log_Printf("OK\n");
        }
        g_libraryError = LIBERR_NONE;
        g = g_game;
        if (g->sound_enabled && !g->bgm_disabled) {
            Log_Printf("Initializing BGM...  ");
            g = g_game;
            if (!Bgm_Init(g->music_settings, g->bgm_resample_method, g->bgm_resample_quality,
                          g->bgm_volume * g->master_volume / 100.0)) {
                Log_Printf("Could not initialize BGM.\n");
                g_game->bgm_disabled = 1;
            } else {
                Log_Printf("OK\n");
                g_bgmBackgroundMode = g_game->bgm_background_mode;
            }
        }
    }

#ifdef MUGEN_PS5
    int gl_profile = MugenPs5_LoadBegin("opengl-startup", NULL);
#endif
    Log_Printf("Initializing graphics...");
    g = g_game;
    Log_Printf("gameCoord %ix%i...", (int)g->game_coord[0], (int)g->game_coord[1]);
    if (!Video_PreInit()) {
        Error_Exit();
    }
    Log_Printf("render mode %i_%i...", g_game->render_mode, g_game->video_flags);
    g = g_game;
    mode = g->render_mode;
    /*
     * Fix (port change): report and validate against the mode the config
     * requested, not the one platform policy already substituted for it.
     * config.c's Android fallback rewrites g_game->render_mode before this
     * point, so `mode` alone always read System: the startup line claimed
     * requested=system for an OpenGL cfg, and MUGEN_STRICT_RENDERER could
     * never fail. The rewrite stays -- the effective mode must still be the
     * one that can run -- and only the request is carried separately.
     */
    requested = mode;
#ifdef ANDROID_PORT
    if (Config_RequestedRenderMode() >= RENDER_SYSTEM) {
        requested = Config_RequestedRenderMode();
    }
#endif
    if (mode < RENDER_SYSTEM || mode > RENDER_OPENGL) {
        Error_Exit();
    }
    g_renderMode = mode;
    Gfx_SelectRenderer(mode);
    Log_Printf("trying %ix%ix%i mode 0x%X...", g->video_width, g->video_height, g->depth, 0);
    Video_SetVRetrace(g_game->vretrace);
    g = g_game;
    if (!Video_SetMode((int)g->game_coord[0], (int)g->game_coord[1], g->video_width, g->video_height, g->depth,
                       g->video_flags)) {
        Log_Printf("failed. ");
#ifdef MUGEN_VITA_GL
        /* Port fix: vitaGL has process-lifetime GXM ownership. Starting SDL's
         * GXM renderer after a partial GL startup would create a second owner. */
        if (VitaGl_OwnsDisplay()) {
            Log_Printf("VitaGL startup failed; exiting without a second GXM owner.\n");
            Error_Exit();
        }
        /* A failure before vitaGL owns GXM (for example metadata allocation
         * or unsupported mode) can still use SDL's System presenter. */
        if (g_renderMode != RENDER_SYSTEM) {
            Log_Printf("Falling back to the system renderer. ");
            g_renderMode = RENDER_SYSTEM;
            g_game->render_mode = RENDER_SYSTEM;
            g_game->depth = 16;
            g_game->stage_fit = 0;
            g_game->system_fit = 0;
            Gfx_SelectRenderer(RENDER_SYSTEM);
            g_libraryError = LIBERR_NONE;
            if (!Video_SetMode((int)g_game->game_coord[0], (int)g_game->game_coord[1],
                               (int)g_game->game_width, (int)g_game->game_height, g_game->depth,
                               g_game->video_flags)) {
                Log_Printf("failed. ");
                Error_Exit();
            }
        } else {
            Error_Exit();
        }
#elif defined(ANDROID_PORT) && defined(MUGEN_GLES)
        /*
         * M8: a GL failure at this point is a failed window/context/loader
         * stage, not a machine that cannot render. Android still has the
         * System path, so recover exactly as the Vita branch does instead of
         * exiting -- the GL qualification below (Gl_Init) only ever saw modes
         * whose context had already been created, so a device that refuses an
         * ES 3.0 context used to quit even though System was available.
         *
         * The requested mode is left alone: MUGEN_STRICT_RENDERER still
         * rejects the substitution, and the startup line reports both.
         */
        if (g_renderMode != RENDER_SYSTEM) {
            Log_Printf("falling back to the system renderer. ");
            Gl_Deinit();
            Android_DestroyGLContext();
            g_renderMode = RENDER_SYSTEM;
            g_game->render_mode = RENDER_SYSTEM;
            g_game->depth = 16;
            g_game->stage_fit = 0;
            g_game->system_fit = 0;
            Gfx_SelectRenderer(RENDER_SYSTEM);
            g_libraryError = LIBERR_NONE;
            if (!Video_SetMode((int)g_game->game_coord[0], (int)g_game->game_coord[1], (int)g_game->game_width,
                               (int)g_game->game_height, g_game->depth, g_game->video_flags)) {
                Log_Printf("failed. ");
                Error_Exit();
            }
        } else {
            Error_Exit();
        }
#elif defined(MUGEN_GLES)
        /*
         * Linux ARM64 GLES port (PROBLEMS.md P1): the desktop renderer used to
         * make a refused GL mode fatal here. The GLES backend can be refused by
         * the driver for reasons that say nothing about the machine -- an ES 2
         * context where ES 3 is required, no complete framebuffer, a shader the
         * driver will not link -- and System is a renderer that works. So this
         * takes the same recovery the Vita and Android branches take, with the
         * reason logged and MUGEN_STRICT_RENDERER still able to reject it.
         *
         * No explicit context teardown: SDL2 owns the window and context, and
         * Sdl2_SetVideoMode destroys the GL one when a non-GL mode replaces it
         * (it tears the pair down when is_gl changes).
         */
        if (g_renderMode != RENDER_SYSTEM) {
            Log_Printf("falling back to the system renderer. ");
            Gl_Deinit();
            g_renderMode = RENDER_SYSTEM;
            g_game->render_mode = RENDER_SYSTEM;
            g_game->depth = 16;
            g_game->stage_fit = 0;
            g_game->system_fit = 0;
            Gfx_SelectRenderer(RENDER_SYSTEM);
            g_libraryError = LIBERR_NONE;
            if (!Video_SetMode((int)g_game->game_coord[0], (int)g_game->game_coord[1], (int)g_game->game_width,
                               (int)g_game->game_height, g_game->depth, g_game->video_flags)) {
                Log_Printf("failed. ");
                Error_Exit();
            }
        } else {
            Error_Exit();
        }
#else
        Error_Exit();
#endif
    }
    Log_Printf("success...");
#ifdef ANDROID_PORT
#ifdef MUGEN_GLES
    /*
     * M8: the GL modes are only usable once the context exists, so the real
     * qualification happens here rather than in the mode table: Gl_Init probes
     * the driver, compiles and links the ES shaders and requires a complete
     * framebuffer. Any failure falls back to System with a reason -- the same
     * recovery the Vita path uses, and the reason MUGEN_STRICT_RENDERER checks.
     */
    if ((g_renderMode == RENDER_OPENGL || g_renderMode == RENDER_OPENGL_SCREEN) && !Gl_Init(1)) {
        Log_Printf("GLES unavailable; falling back to the system renderer. ");
        g_renderMode = RENDER_SYSTEM;
        g_game->render_mode = RENDER_SYSTEM;
        g_game->depth = 16;
        g_game->stage_fit = 0;
        g_game->system_fit = 0;
        Gfx_SelectRenderer(RENDER_SYSTEM);
        g_libraryError = LIBERR_NONE;
        if (!Video_SetMode((int)g_game->game_coord[0], (int)g_game->game_coord[1], g_game->video_width,
                           g_game->video_height, g_game->depth, g_game->video_flags)) {
            Log_Printf("failed. ");
            Error_Exit();
        }
    }
#endif
#endif
    /* M6 (plan section 10.1 + 10.10): requested mode vs effective renderer,
     * once. requested is what the config asked (DirectX reports as its System
     * alias); effective is what g_renderMode selected after any fallback.
     * Strict mode (plan section 10.8, opt-in via MUGEN_STRICT_RENDERER=1)
     * turns a silent fallback into a fatal error for qualification runs.
     * Normal runs keep the recovery with its reason. */
    {
        int directx = (g->video_flags & VIDEO_DIRECTX) != 0;
        Gfx_LogRenderer(requested, g_renderMode, directx);
        if (requested != g_renderMode && getenv("MUGEN_STRICT_RENDERER") != NULL) {
            Log_Printf("strict renderer: requested mode %d unavailable (effective %d)\n", requested,
                       g_renderMode);
            Error_Exit();
        }
    }
#ifdef MUGEN_PS5
    MugenPs5_LoadEnd(gl_profile, g_renderMode == RENDER_OPENGL || g_renderMode == RENDER_OPENGL_SCREEN);
#endif
    if (g_bgmInitialized && (g_game->video_flags & VIDEO_FULLSCREEN)) {
        g_bgmBackgroundMode = 0;
    }
    Log_Printf("OK\n");
    g_game->window_active = 1;

    Log_Printf("Setting callbacks...");
    g_onActivate = System_OnActivate;
    Log_Printf("OK\n");

    Log_Printf("Initializing font...");
    if (TTF_Init() != 0) {
        Log_Printf("failed. ");
        Error_Exit();
    }
#ifdef _WIN32
    if (SHGetFolderPathA(NULL, CSIDL_FONTS, NULL, 0, fonts) == S_OK) {
        strncpy(g_systemFontDir, fonts, 0x1FF);
        g_systemFontDirPtr = g_systemFontDir;
    }
#else
    /*
     * POSIX: the equivalent is the XDG font directory. Compat_FontsDir returns
     * the first that exists, so the system font search below has a real path.
     */
    {
        const char *fdir = Compat_FontsDir();
        if (fdir != NULL) {
            strncpy(g_systemFontDir, fdir, 0x1FF);
            g_systemFontDirPtr = g_systemFontDir;
        }
    }
#endif
    Log_Printf("OK\n");

    Log_Printf("Initializing game variables...");
    if (!GameVars_Init()) {
        Error_Exit();
    }
    Log_Printf("OK\n");
    Log_Printf("Session RNG seed is %u\n", g_game->session_seed);
    Log_Printf("Loading system fonts...");
    if (!System_LoadFonts()) {
        Error_Exit();
    }
    Log_Printf("OK\n");

    Log_Printf("Loading options...\n");
    Options_SetDefaults();
    Options_Load();
    Log_Printf("Options loaded OK\n");
    /* Port addition: dump the joystick bindings the config ended up with, so a
     * pad that opens but never presses anything can be diagnosed against the
     * codes Pads_Init reported for the actual device. */
    Pads_LogBindings();
    g = g_game;
    if (args->ai_level > 0) {
        g->difficulty = args->ai_level;
    }
    if (args->speed >= -9 && args->speed <= 9) {
        g->option_game_speed = args->speed;
    }

    Log_Printf("Loading system...\n");
    if (args->motif[0] != '\0') {
        g = g_game;
        strcpy(g->motif_dir, "data/");
        Path_Split(args->motif, g->motif_dir + 5, g->motif_file);
    }
#ifdef MUGEN_PS5
    MugenPs5_BeginAssetIo("system assets");
#endif
    int motif_loaded = System_LoadMotif();
#ifdef MUGEN_PS5
    MugenPs5_EndAssetIo();
#endif
    if (!motif_loaded) {
        Error_Printf("Error loading system data: %s%s\n", g_game->motif_dir, g_game->motif_file);
        Error_Exit();
    }
    if (!Lua_Init()) {
        Error_Printf("Error initializing lua state");
        Error_Exit();
    }
    if (!Console_Init()) {
        Error_Printf("Error initializing console");
        Error_Exit();
    }
    Sound_SetVolume(g_game->master_volume / 100.0 * g_game->wav_volume);
    Log_Printf("System loaded OK\n");
    g = g_game;
    Gfx_SetCoordSpace((int)g->motif_coord[0], (int)g->motif_coord[1], g->system_fit);
}

/* 0x0041AEA0: shuts everything down in reverse order and ends with SDL_Quit. */
/*
 * Port addition (M8, RENDERING_PLAN 12.6): rebuilds video on the System renderer
 * after a GL restore failed.
 *
 * Called from main.c between gameflow passes, once the active screen has been
 * unwound through its normal cleanup. It is deliberately *not* a second
 * System_Init:
 *
 *   - System_Init re-reads mugen.cfg, so it would select OpenGL again and the
 *     resume would loop back into a renderer that cannot start. The effective
 *     mode is therefore forced to System here, while the *requested* mode stays
 *     as configured for the log line and MUGEN_STRICT_RENDERER.
 *   - System_Init also re-initialises audio, Lua and the game variables. None of
 *     that is broken by losing a GL context, and repeating it would leak or
 *     restart subsystems the user can hear.
 *   - Only the video mode and the screen buffer belong to the renderer that
 *     failed, so only those are rebuilt.
 */
void System_ReinitVideo(void)
{
    GameVars *g = g_game;
    ConsoleView *view = g_console != NULL ? &g_console->view : NULL;

    Log_Printf("Reinitialising video for the system renderer...");
    /* The screen buffer belongs to the renderer that failed: a GL vbuf cannot
     * survive the context going away, and a surface would be the wrong depth. */
    if (g != NULL && g->screen != NULL) {
        Gfx_SetRenderTarget(NULL, 0);
        SpriteSet_Free(g->screen);
        g->screen = NULL;
        g->render_target = NULL;
    }
    /*
     * Renderer-specific assets. Under the GL renderer the motif, its fonts and
     * the system sprite sets hold GL textures, and the software renderer would
     * read a GlTex as pixel data -- that is a null dereference, not a wrong
     * picture. They are released here and reloaded below, after the software
     * mode exists, so nothing outlives the renderer that created it.
     */
    System_FreeMotif();
    /* Port fix: clear cached borrowers before freeing the shared fonts, and
     * release privately owned GL fonts before selecting the software renderer. */
    if (view != NULL) {
        ConsoleView_ReleaseFont(view);
    }
    if (g->options_font != NULL && g->options_font != g->font_medium) {
        Font_Free(g->options_font);
    }
    g->options_font = NULL;
    if (g->font_small != NULL) {
        Font_Free(g->font_small);
        g->font_small = NULL;
    }
    if (g->font_medium != NULL) {
        Font_Free(g->font_medium);
        g->font_medium = NULL;
    }
#if defined(ANDROID_PORT) && defined(MUGEN_GLES)
    /* GL_Deinit and the GL window teardown exist only when the GLES backend is
     * compiled in; the guard used to be ANDROID_PORT alone, which broke the
     * default (MUGEN_GLES=OFF) APK build. */
    Gl_Deinit();
    Android_DestroyGLContext();
#endif
    Video_Deinit();

    g = g_game;
    g_renderMode = RENDER_SYSTEM;
    g->render_mode = RENDER_SYSTEM;
    g->depth = 16;
    g->stage_fit = 0;
    g->system_fit = 0;
    /* A cold start on System never sets this; the GL selection adds it. */
    g->video_flags &= ~VIDEO_HWBLIT;
    Gfx_SelectRenderer(RENDER_SYSTEM);

    /* Port fix: deinit also releases scratch storage and the rotation table. */
    if (!Video_PreInit() ||
        !Video_SetMode((int)g->game_coord[0], (int)g->game_coord[1], g->video_width, g->video_height,
                       g->depth, g->video_flags)) {
        Log_Printf("failed. ");
        Error_Exit();
    }
    g = g_game;
    g->screen = Screen_CreateGame(g->depth, (int)g->game_coord[0], (int)g->game_coord[1]);
    g = g_game;
    if (g->screen == NULL) {
        Log_Printf("Can't create screen buffer. ");
        Error_Exit();
    }
    Gfx_SetRenderTarget(g->screen, 0);
    g_gfxClear(0);
    g = g_game;
    g->render_target = g->screen;
    Gfx_SetClipRect(0, 0, g_targetWidth, g_targetHeight);

    /*
     * Report the swap the same way start-up does: the *requested* mode is still
     * the configured one, so the log distinguishes "restored on the requested
     * renderer" from "fell back after a failed restore", and strict mode treats
     * this fallback as disqualifying just as it does at start-up.
     */
    {
        int requested = Config_RequestedRenderMode();
        int directx = (g->video_flags & VIDEO_DIRECTX) != 0;

        Gfx_LogRenderer(requested, g_renderMode, directx);
        if (requested != g_renderMode && getenv("MUGEN_STRICT_RENDERER") != NULL) {
            Log_Printf("strict renderer: requested mode %d unavailable (effective %d) after a failed "
                       "context restore\n", requested, g_renderMode);
            Error_Exit();
        }
    }

    /* Rebuild what was released above, now against the software renderer. This
     * is the same pair of calls System_Init makes; audio, Lua, the console and
     * the game variables are untouched because losing a GL context does not
     * affect them. */
    Log_Printf("OK (%dx%d, depth %d); reloading system fonts and motif...", g_videoWidth, g_videoHeight,
               g->depth);
    if (!System_LoadFonts()) {
        Error_Exit();
    }
    if (view != NULL) {
        ConsoleView_LoadFont(view);
        view->w = (float)(g_videoWidth - 20);
    }
    if (!System_LoadMotif()) {
        Error_Printf("Error reloading system data after the renderer fallback\n");
        Error_Exit();
    }
    g = g_game;
    Gfx_SetCoordSpace((int)g->motif_coord[0], (int)g->motif_coord[1], g->system_fit);
    Log_Printf("OK\n");
}


void System_Deinit(void)
{
    GameVars *g;
    int elapsed;

    g = g_game;
    g->end_ticks = (int)Timer_GetTicks();
    elapsed = g->end_ticks - g->start_ticks;
    if (!g->no_frame_stats) {
        if (g_timerTicksPerSecond > 0) {
            Log_Printf("Frames      : %u\nTime elapsed: %.3f sec\n", g->frames,
                       (double)(unsigned int)elapsed / g_timerTicksPerSecond);
            Log_Printf("ticks: %lu, tps: %lu, start %lu, end %lu\n", elapsed, g_timerTicksPerSecond,
                       g_game->start_ticks, g_game->end_ticks);
        }
        Log_Printf("\n");
    }

    Log_Printf("Unloading match assets\n");
    Match_FreeAssets();
    Players_ReleaseSlots();
    Players_Free();
    Stage_Unload(&g_game->stage);
    g_game->match_loaded = 0;
    Log_Printf("Clearing player cache...");
    PlayerCache_Clear();
    Log_Printf("OK\n");

    Log_Printf("Freeing character info...");
    g = g_game;
    if (g->char_info != NULL) {
        free(g->char_info);
    }
    if (g->char_info_2 != NULL) {
        free(g->char_info_2);
    }
    Log_Printf("OK\n");
    if (!g_game->quick_vs) {
        Log_Printf("Freeing select screen...");
        if (g_game->select_screen != NULL) {
            free(g_game->select_screen);
        }
        Log_Printf("OK\n");
    }
    Log_Printf("Freeing fight data...");
    Fight_Free();
    Log_Printf("OK\n");
    Console_Free();
    if (g_luaState != NULL) {
        lua_close(g_luaState);
        g_luaState = NULL;
        g_luaHook1 = (void *)Stub_ReturnZero;
        g_luaHook2 = (void *)Stub_Nop;
    }
    Log_Printf("Freeing system data...");
    System_FreeMotif();
    Log_Printf("OK\n");
    Log_Printf("Freeing game variables...");
    GameVars_Free();
    Log_Printf("OK\n");

    Log_Printf("Deinitializing input...");
    Events_Deinit();
    Log_Printf("pad...");
    Input_DeinitPads();
    Log_Printf("keyboard...");
    if (g_keyboardActive) {
        g_keyHandler = 0;
        memset(g_keyState, 0, sizeof(g_keyState));
        g_keyboardQueueWrite = 0;
        g_keyboardQueueRead = 0;
        g_keyboardActive = 0;
    }
    Log_Printf("OK\n");
    TTF_Quit();
    Log_Printf("Removing callbacks...");
    g_onActivate = NULL;
    Log_Printf("OK\n");
    Log_Printf("Deintializing timer...");
    if (g_timerInitialized) {
        if (!g_timerPerformance) {
            timeEndPeriod(1);
        }
        g_timerInitialized = 0;
    }
    Log_Printf("OK\n");
    Log_Printf("Deinitializing graphics...");
    Video_Deinit();
    Log_Printf("OK\n");
    Log_Printf("Deinitializing BGM...");
    Bgm_Deinit();
    Log_Printf("OK\n");
    Log_Printf("Deinitializing sound...");
    Sound_Deinit();
    Log_Printf("OK\n");
    SDL_Quit();
}

/* ------------------------------------------------------------------ input */

/* Entries of g_keyMap (input codes); KEYMAP_NONE is where unassigned keys go. */
#define KEYMAP_SIZE 0x280
#define KEYMAP_NONE 0x280
#define KEYMAP_KEY_SHIFT 0x200      /* in a built-in key: the code is ORed with KEYMAP_SHIFTED */
#define KEYMAP_SHIFTED 0x1000

#define INPUT_KEYS 11

/* .rdata 0x4F1EDC: key slot of each built-in key below. */
static const int input_key_slots[INPUT_KEYS] = {
    KEY_JUMP, KEY_CROUCH, KEY_LEFT, KEY_RIGHT, KEY_A, KEY_B, KEY_C, KEY_X, KEY_Y, KEY_Z, KEY_START,
};

/* .rdata 0x4F2038: built-in bindings use the engine's saved key IDs.
 * SDL2 keycodes are translated at the event boundary, never used as indices. */
static const int input_builtin_keys[2][INPUT_KEYS] = {
    { ENGINE_KEY_UP, ENGINE_KEY_DOWN, ENGINE_KEY_LEFT, ENGINE_KEY_RIGHT, SDLK_COMMA, SDLK_PERIOD, SDLK_SLASH,
      SDLK_l, SDLK_SEMICOLON, SDLK_QUOTE, SDLK_RETURN },
    { SDLK_w, SDLK_s, SDLK_a, SDLK_d, SDLK_f, SDLK_g, SDLK_h, SDLK_r, SDLK_t, SDLK_y, SDLK_u },
};

/* Gives the unassigned (0) entries 1..12 of a key map the "none" value. */
static void Input_FillUnassigned(int *keys, int none)
{
    int i;

    for (i = 1; i < KEY_COUNT; i++) {
        if (keys[i] == 0) {
            keys[i] = none;
        }
    }
}

/*
 * 0x0041B1E0: activates the joystick maps of the players that use a
 * joystick, reopens the pads and reinstalls the input callbacks.
 */
void Input_InitPads(void)
{
    GameVars *g = g_game;

    memcpy(g->joy_keys_active[0], g->joy_keys[0], sizeof(g->joy_keys_active[0]));
    memcpy(g->joy_keys_active[1], g->joy_keys[1], sizeof(g->joy_keys_active[1]));
    if (!g->use_joystick[0]) {
        memset(g->joy_keys_active[0], 0, sizeof(g->joy_keys_active[0]));
        Input_FillUnassigned(g->joy_keys_active[0], JOY_NONE);
    }
    if (!g->use_joystick[1]) {
        memset(g->joy_keys_active[1], 0, sizeof(g->joy_keys_active[1]));
        Input_FillUnassigned(g->joy_keys_active[1], JOY_NONE);
    }
    if (g_padsActive) {
        Log_Printf("Deinitializing pads\n");
        Input_DeinitPads();
        g = g_game;
    }
    if ((g->use_joystick[0] || g->use_joystick[1]) && !g->nojoy) {
        Log_Printf("Initializing pads...");
        if (!g_padsActive && Pads_Init()) {
            Log_Printf("OK\n");
        } else {
            g_game->use_joystick[1] = 0;
            g_game->use_joystick[0] = 0;
            Log_Printf("failed\n");
        }
    }
    Log_Printf("Reinitializing input engine...");
    g_keyHandler = 0;
    g_padHandler = 0;
    if (!Events_Init()) {
        Error_Fatal("Can't init input\n");
    }
    Log_Printf("OK\n");
}

/* 0x0041B340: fills GameVars.input_keys with the built-in keys. */
void Input_Init(void)
{
    int (*keys)[KEY_COUNT] = g_game->input_keys;
    int p, i;

    for (p = 0; p < 2; p++) {
        for (i = 0; i < INPUT_KEYS; i++) {
            keys[p][input_key_slots[i]] = input_builtin_keys[p][i];
        }
    }
}

/* Port addition: the mapping-table part of 0x0041B380, separated so hotplug
 * can publish bindings without clearing pending input events. */
int Input_UpdateMap(void)
{
    /* One spare entry: unassigned keys land on map[KEYMAP_NONE], which is never copied. */
    int map[KEYMAP_SIZE + 1];
    int pass, p, i;

    memset(map, 0, KEYMAP_SIZE * sizeof(int));
    for (pass = 0; pass < 2; pass++) {
        InputTranslateFn translate = Input_TranslateKey;

        if (pass != 0) {
            translate = Input_TranslateJoy;
        }
        for (p = 0; p < 2; p++) {
            /*
             * Fix (port change): a disabled input device contributes nothing.
             * The original trusted the bindings alone, so a player with
             * p<n>.usekeyboard = 0 still had the keyboard mapped whenever the
             * keys array happened to be populated. joy_keys_active is already
             * zeroed by Config_Load when p<n>.joystick.type is 0; the keys
             * array had no equivalent guard.
             */
            const int *keys;

            if (pass == 0 && !g_game->use_keyboard[p]) {
                continue;
            }
            keys = pass == 0 ? g_game->keys[p] : g_game->joy_keys_active[p];

            for (i = 0; i < INPUT_KEYS; i++) {
                /* The translation of the built-in key is Input_TranslateKey, inlined. */
                int builtin = input_builtin_keys[p][i];
                int code = builtin & ~KEYMAP_KEY_SHIFT;

                if (code == KEY_NONE || code == 0) {
                    code = KEYMAP_NONE;
                } else if (builtin & KEYMAP_KEY_SHIFT) {
                    code |= KEYMAP_SHIFTED;
                }
                /*
                 * Fix (port change): translate() passes the configured value
                 * through, and Config_ReadKeys accepts whatever atoi() made of
                 * it, so a binding of 129 became 129 + INPUT_PAD_BASE = 641 and
                 * wrote one past this 641-entry array. Reject anything outside
                 * the map before indexing; an out-of-range binding simply
                 * contributes nothing, which is what an unusable key does.
                 */
                {
                    int idx = translate(keys[input_key_slots[i]]);

                    if (idx >= 0 && idx < KEYMAP_SIZE) {
                        map[idx] = code;
                    }
                }
            }
        }
    }
    Log_Printf("Remapping keys...");
    if (g_keyMap == NULL) {
        g_keyMap = calloc(4, KEYMAP_SIZE + 1);  /* sic: count and size swapped, 0xA04 bytes */
        if (g_keyMap == NULL) {
            return 0;
        }
    }
    memcpy(g_keyMap, map, KEYMAP_SIZE * sizeof(int));
    Log_Printf("OK\n");
    return 1;
}

/* 0x0041B380: full input reset, used on startup and explicit remapping. */
int Input_Remap(void)
{
    if (!Input_UpdateMap()) {
        return 0;
    }
    Log_Printf("Reinitializing input engine...");
    g_keyHandler = 0;
    g_padHandler = 0;
    if (!Events_Init()) {
        return 0;
    }
    Log_Printf("OK\n");
    return 1;
}

/* ------------------------------------------------------------- fight.def */

/*
 * The fight.def loader repeats the same sequences for every bar, face and
 * name block (inlined or copied in the original, which has no helpers for
 * them); they are factored out below without changing the order of calls.
 * Group lookups the original inlined use Ini_SelectGroup, which does the
 * same ("[lang.name]" first, then "[name]").
 */

/* value of key as an int, if present. */
static void Fight_ReadInt(Ini *ini, const char *key, int *out)
{
    const char *value = Ini_GetValue(ini, key);

    if (value != NULL) {
        *out = atoi(value);
    }
}

static int Fight_SelectGroup(Ini *ini, const char *name, const char *missing)
{
    if (Ini_SelectGroup(ini, name) == -1) {
        Error_Printf(missing);
        return 0;
    }
    return 1;
}

/* p<n>.pos, .range.x, .bg0..bg2, .mid and .front of a life or power bar. */
static void Fight_LoadBar(Ini *ini, FightBar *bar, int player, char *key)
{
    int i;

    bar->bg[0].displaytime = 1;
    bar->bg[1].displaytime = 1;
    bar->bg[2].displaytime = 1;
    bar->mid.displaytime = 1;
    bar->front.displaytime = 1;
    sprintf(key, "p%i.pos", player);
    Ini_Scanf(ini, key, "%i,%i", &bar->pos[0], &bar->pos[1]);
    sprintf(key, "p%i.range.x", player);
    Ini_Scanf(ini, key, "%i,%i", &bar->range[0], &bar->range[1]);
    for (i = 0; i < 3; i++) {
        sprintf(key, "p%i.bg%i", player, i);
        SysElem_Read(&bar->bg[i], key, ini);
    }
    sprintf(key, "p%i.mid", player);
    SysElem_Read(&bar->mid, key, ini);
    sprintf(key, "p%i.front", player);
    SysElem_Read(&bar->front, key, ini);
}

/* The old single "<key>" background, loaded only when <key>.spr or <key>.anim exists. */
static void Fight_LoadOldBg(Ini *ini, SysElem *e, char *key, char *spr_key, char *anim_key)
{
    sprintf(spr_key, "%s.spr", key);
    sprintf(anim_key, "%s.anim", key);
    if (Ini_GetValue(ini, spr_key) != NULL || Ini_GetValue(ini, anim_key) != NULL) {
        SysElem_Read(e, key, ini);
    }
}

/* p<n>.pos, .bg0..bg2, .bg, .face and .facing of player index i. */
static void Fight_LoadFace(Ini *ini, FightFace *face, int i, char *key, char *spr_key, char *anim_key)
{
    FightFacePlayer *p = &face->p[i];
    int player = i + 1;
    int j;

    sprintf(key, "p%i.pos", player);
    Ini_Scanf(ini, key, "%i,%i", &face->pos_x[i], &face->pos_y[i]);
    for (j = 0; j < 3; j++) {
        sprintf(key, "p%i.bg%i", player, j);
        SysElem_Read(&p->bg[j], key, ini);
    }
    sprintf(key, "p%i.bg", player);
    Fight_LoadOldBg(ini, &p->bg[0], key, spr_key, anim_key);
    sprintf(key, "p%i.face", player);
    SysElem_Read(&p->face, key, ini);
    sprintf(key, "p%i.facing", player);
    Fight_ReadInt(ini, key, &face->facing[i]);
}

/* p<n>.pos, .bg and .name of player index i. */
static void Fight_LoadName(Ini *ini, FightName *name, int i, char *key)
{
    int player = i + 1;

    sprintf(key, "p%i.pos", player);
    Ini_Scanf(ini, key, "%i,%i", &name->pos_x[i], &name->pos_y[i]);
    sprintf(key, "p%i.bg", player);
    SysElem_Read(&name->bg[i], key, ini);
    sprintf(key, "p%i.name", player);
    SysElem_Read(&name->name[i], key, ini);
}

/* Copies the texts of a combo counter's font elements into its format strings. */
static void Fight_SetComboFormats(FightCombo *c)
{
    strncpy(c->text_fmt, c->text.text, sizeof(c->text_fmt));
    c->text_fmt[sizeof(c->text_fmt) - 1] = '\0';
    strncpy(c->counter_fmt, c->counter.text, sizeof(c->counter_fmt));
    /* Bug kept: terminates text_fmt again, so a 64-character counter text leaves counter_fmt unterminated. */
    c->text_fmt[sizeof(c->text_fmt) - 1] = '\0';
    if (c->counter_fmt[0] == '\0') {
        strcpy(c->counter_fmt, "%i");
    }
}

/* Turns each "%%" into "%" in place. */
static void Fight_CollapsePercents(char *s)
{
    int i = 0, j = 0;

    if (s[0] != '\0') {
        do {
            if (s[i] != '%' || s[i + 1] != '%') {
                s[j++] = s[i];
            }
            i++;
        } while (s[i] != '\0');
    }
    s[j] = '\0';
}

/*
 * 0x0041B500: loads the fight screen definition (fight.def) into
 * GameVars.fight / fightfx_*, then allocates the explod lists. Returns 0 on
 * error, as in the original without freeing the parsed file or anything
 * loaded so far.
 */
int Fight_Load(const char *path)
{
    static const struct {
        const char *key;
        int icon;
    } win_icons[] = {
        { "p%i.n", WIN_ICON_N }, { "p%i.s", WIN_ICON_S }, { "p%i.h", WIN_ICON_H },
        { "p%i.throw", WIN_ICON_THROW }, { "p%i.t", WIN_ICON_T }, { "p%i.c", WIN_ICON_C },
        { "p%i.suicide", WIN_ICON_SUICIDE }, { "p%i.teammate", WIN_ICON_TEAMMATE },
        { "p%i.perfect", WIN_ICON_PERFECT },
    };
    FightDef *fd = &g_game->fight;
    FightRound *r = &fd->round;
    FightWinIcon *w = &fd->winicon;
    char key[0xC0];
    char spr_key[0x40];
    char anim_key[0x40];
    char found[0x200];
    char dir[0x200];
    const char *dirs[6];
    const char *value;
    const char *line;
    Stream *s;
    Ini *ini;
    GameVars *g;
    float center;
    int i, j;

    Log_Printf("    Opening fight data file %s...", path);
    s = Stream_OpenFile(path, "rt");
    ini = NULL;
    if (s != NULL) {
        ini = Ini_Parse(s, INI_MODE_READ);
        Stream_Close(s);
    }
    if (ini == NULL) {
        Error_Printf("Can't open %s\n", path);
        return 0;
    }
    Log_Printf("OK\n");
    if (path[0] == '\0') {
        dir[0] = '\0';
    } else {
        for (i = (int)strlen(path) - 1; i >= 0 && path[i] != '\\' && path[i] != '/'; i--) {
        }
        i++;
        if (i > 0) {
            strncpy(dir, path, i);
        }
        dir[i] = '\0';
    }

    /* [Files] */
    Log_Printf("    Reading [Files]...");
    if (!Fight_SelectGroup(ini, "Files", "Missing files info\n")) {
        return 0;
    }
    value = Ini_GetValue(ini, "sff");
    if (value == NULL) {
        Error_Printf("Can't read Files|sff\n");
        return 0;
    }
    fd->sff = Sff_FindAndLoad(value, found, dir);
    if (fd->sff == NULL) {
        Error_Printf("Can't load %s\n", value);
        return 0;
    }
    value = Ini_GetValue(ini, "snd");
    if (value == NULL) {
        Error_Printf("Can't read Files|snd\n");
        return 0;
    }
    if (g_sndActive == 1) {
        if (!File_Find(value, found, NULL, dir)) {
            return 0;
        }
        fd->snd = Snd_Load(found);
        if (fd->snd == NULL) {
            Error_Printf("Can't load %s\n", value);
            return 0;
        }
    } else {
        fd->snd = NULL;
    }
    value = Ini_GetValue(ini, "fightfx.sff");
    if (value == NULL) {
        Error_Printf("Can't read Files|fightfx.sff\n");
        return 0;
    }
    g_game->fightfx_sff = Sff_FindAndLoad(value, found, dir);
    if (g_game->fightfx_sff == NULL) {
        Error_Printf("Can't load %s\n", value);
        return 0;
    }
    value = Ini_GetValue(ini, "fightfx.air");
    if (value == NULL) {
        Error_Printf("Can't read Files|fightfx.air\n");
        return 0;
    }
    if (!File_Find(value, found, NULL, dir)) {
        return 0;
    }
    g_game->fightfx_anim = Anim_Load(found);
    if (g_game->fightfx_anim == NULL) {
        Error_Printf("Can't load %s\n", value);
        return 0;
    }
    value = Ini_GetValue(ini, "common.snd");
    if (value == NULL) {
        Error_Printf("Can't read Files|common.snd\n");
        return 0;
    }
    if (g_sndActive == 1) {
        if (!File_Find(value, found, NULL, dir)) {
            return 0;
        }
        g_game->fight.common_snd = Snd_Load(found);
        if (g_game->fight.common_snd == NULL) {
            Error_Printf("Can't load %s\n", value);
            return 0;
        }
    } else {
        g_game->fight.common_snd = NULL;
    }
    Log_Printf("OK\n");
    Log_Printf("    Loading fonts...");
    dirs[0] = dir;
    dirs[1] = g_game->motif_dir;
    dirs[2] = "./";
    dirs[3] = "data/";
    dirs[4] = "font/";
    dirs[5] = NULL;
    Fonts_Load(ini, fd->fonts, dirs);
    Log_Printf("OK\n");

    /* The first "[Begin Action n]" group, if any, starts the fight animations. */
    ini->group = -1;
    line = Ini_NextGroup(ini);
    while (!Str_StartsWithI(line + 1, "begin action ")) {     /* no NULL check before the first test */
        line = Ini_NextGroup(ini);
        if (line == NULL) {
            break;
        }
    }
    if (line != NULL) {
        Log_Printf("    Load fight anim...");
        fd->anim = Anim_Parse(ini);
        if (fd->anim == NULL) {
            Error_Printf("Error loading anim in Files\n");
            return 0;
        }
        Log_Printf("OK\n");
    }

    g_game->fightfx_scale = 1.0f;
    if (Ini_SelectGroup(ini, "fightfx") != -1) {
        Ini_GetFloat(ini, "scale", &g_game->fightfx_scale);
    }

    /* Life and power bars. */
    Log_Printf("    Reading [Lifebar]...");
    if (!Fight_SelectGroup(ini, "Lifebar", "Missing lifebar info\n")) {
        return 0;
    }
    for (i = 0; i < 2; i++) {
        Fight_LoadBar(ini, &fd->lifebar[i], i + 1, key);
    }
    Log_Printf("[Turns Lifebar]...");
    if (!Fight_SelectGroup(ini, "Turns Lifebar", "Missing turns lifebar info\n")) {
        return 0;
    }
    for (i = 0; i < 2; i++) {
        Fight_LoadBar(ini, &fd->turns_lifebar[i], i + 1, key);
    }
    Log_Printf("[Simul Lifebar]...");
    if (!Fight_SelectGroup(ini, "Simul Lifebar", "Missing simul lifebar info\n")) {
        return 0;
    }
    for (i = 0; i < 4; i++) {
        Fight_LoadBar(ini, &fd->simul_lifebar[i], i + 1, key);
    }
    Log_Printf("[Powerbar]...");
    if (!Fight_SelectGroup(ini, "Powerbar", "Missing Powerbar info\n")) {
        return 0;
    }
    for (i = 0; i < FIGHT_LEVEL_SNDS; i++) {
        fd->level_snd_group[i] = -1;
    }
    for (i = 0; i < 2; i++) {
        Fight_LoadBar(ini, &fd->powerbar[i], i + 1, key);
        sprintf(key, "p%i.counter", i + 1);
        SysElem_Read(&fd->powerbar_counter[i], key, ini);
    }
    for (i = 0; i < FIGHT_LEVEL_SNDS; i++) {
        sprintf(spr_key, "level%i.snd", i);
        Ini_Scanf(ini, spr_key, "%i,%i", &fd->level_snd_group[i], &fd->level_snd_number[i]);
    }

    /* Faces. */
    Log_Printf("\n    [Face]...");
    if (!Fight_SelectGroup(ini, "face", "Missing face info\n")) {
        return 0;
    }
    fd->face.facing[0] = 1;
    fd->face.facing[1] = -1;
    for (i = 0; i < 2; i++) {
        Fight_LoadFace(ini, &fd->face, i, key, spr_key, anim_key);
    }
    Log_Printf("[Simul Face]...");
    if (!Fight_SelectGroup(ini, "simul face", "Missing simul face info\n")) {
        return 0;
    }
    fd->simul_face.facing[2] = 1;
    fd->simul_face.facing[0] = 1;
    fd->simul_face.facing[3] = -1;
    fd->simul_face.facing[1] = -1;
    for (i = 0; i < 4; i++) {
        Fight_LoadFace(ini, &fd->simul_face, i, key, spr_key, anim_key);
    }
    Log_Printf("[Turns Face]...");
    if (!Fight_SelectGroup(ini, "turns face", "Missing turns face info\n")) {
        return 0;
    }
    fd->turns_face.facing[0] = 1;
    fd->turns_face.facing[1] = -1;
    for (i = 0; i < 2; i++) {
        FightTeammate *tm = &fd->turns_teammate[i];
        int player = i + 1;

        Fight_LoadFace(ini, &fd->turns_face, i, key, spr_key, anim_key);
        sprintf(key, "p%i.teammate.pos", player);
        Ini_Scanf(ini, key, "%i,%i", &tm->pos[0], &tm->pos[1]);
        sprintf(key, "p%i.teammate.spacing", player);
        Ini_Scanf(ini, key, "%i,%i", &tm->spacing[0], &tm->spacing[1]);
        for (j = 0; j < 3; j++) {
            sprintf(key, "p%i.teammate.bg%i", player, j);
            SysElem_Read(&tm->bg[j], key, ini);
        }
        sprintf(key, "p%i.teammate.bg", player);
        Fight_LoadOldBg(ini, &tm->bg[0], key, spr_key, anim_key);
        sprintf(key, "p%i.teammate.face", player);
        SysElem_Read(&tm->face, key, ini);
        sprintf(key, "p%i.teammate.ko", player);
        SysElem_Read(&tm->ko, key, ini);
        sprintf(key, "p%i.teammate.facing", player);
        Fight_ReadInt(ini, key, &fd->turns_face.facing[i]);   /* sic: overwrites p<n>.facing */
    }

    /* Names. */
    Log_Printf("\n    [Name]...");
    if (!Fight_SelectGroup(ini, "name", "Missing name info\n")) {
        return 0;
    }
    for (i = 0; i < 2; i++) {
        Fight_LoadName(ini, &fd->name, i, key);
    }
    Log_Printf("[Simul Name]...");
    if (!Fight_SelectGroup(ini, "simul name", "Missing simul name info\n")) {
        return 0;
    }
    for (i = 0; i < 4; i++) {
        Fight_LoadName(ini, &fd->simul_name, i, key);
    }
    Log_Printf("[Turns Name]...");
    if (!Fight_SelectGroup(ini, "turns name", "Missing turns name info\n")) {
        return 0;
    }
    for (i = 0; i < 4; i++) {
        Fight_LoadName(ini, &fd->turns_name, i, key);
    }

    /* Timer. */
    Log_Printf("\n    [Time]...");
    if (!Fight_SelectGroup(ini, "time", "Missing time info\n")) {
        return 0;
    }
    fd->time.frames_per_count = 60;
    Ini_Scanf(ini, "pos", "%i,%i", &fd->time.pos[0], &fd->time.pos[1]);
    SysElem_Read(&fd->time.bg, "bg", ini);
    SysElem_Read(&fd->time.counter, "counter", ini);
    Fight_ReadInt(ini, "framespercount", &fd->time.frames_per_count);

    /* Combo counters: one setting for both teams ("pos" given, team 2 mirrored) or team1.* / team2.*. */
    Log_Printf("[Combo]...");
    if (!Fight_SelectGroup(ini, "combo", "Missing combo info\n")) {
        return 0;
    }
    if (Ini_GetValue(ini, "pos") != NULL) {
        for (i = 0; i < 2; i++) {
            FightCombo *c = &fd->combo[i];

            c->pos[0] = 10;
            c->pos[1] = 80;
            c->start_x = -40;
            c->displaytime = 90;
            Ini_Scanf(ini, "pos", "%i,%i", &c->pos[0], &c->pos[1]);
            Fight_ReadInt(ini, "start.x", &c->start_x);
            SysElem_Read(&c->counter, "counter", ini);
            Fight_ReadInt(ini, "counter.shake", &c->shake);
            SysElem_Read(&c->text, "text", ini);
            Fight_ReadInt(ini, "displaytime", &c->displaytime);
            Fight_SetComboFormats(c);
        }
        fd->combo[1].counter.font_align = SYSELEM_ALIGN_RIGHT;
        fd->combo[1].text.font_align = SYSELEM_ALIGN_RIGHT;
        fd->combo[0].counter.font_align = SYSELEM_ALIGN_LEFT;
        fd->combo[0].text.font_align = SYSELEM_ALIGN_LEFT;
        fd->combo[1].start_x = g_targetWidth - fd->combo[1].start_x - 1;
        fd->combo[1].pos[0] = 319 - fd->combo[1].pos[0];
    } else {
        for (i = 0; i < 2; i++) {
            FightCombo *c = &fd->combo[i];
            int team = i + 1;

            sprintf(key, "team%i.pos", team);
            Ini_Scanf(ini, key, "%i,%i", &c->pos[0], &c->pos[1]);
            sprintf(key, "team%i.start.x", team);
            Fight_ReadInt(ini, key, &c->start_x);
            sprintf(key, "team%i.counter", team);
            SysElem_Read(&c->counter, key, ini);
            sprintf(key, "team%i.counter.shake", team);
            Fight_ReadInt(ini, key, &c->shake);
            sprintf(key, "team%i.text", team);
            SysElem_Read(&c->text, key, ini);
            sprintf(key, "team%i.displaytime", team);
            Fight_ReadInt(ini, key, &c->displaytime);
            Fight_SetComboFormats(c);
        }
    }

    /* Round announcements. */
    Log_Printf("[Round]...");
    if (!Fight_SelectGroup(ini, "round", "Missing round info\n")) {
        return 0;
    }
    g = g_game;
    r->start_waittime = 30;
    r->intro_time = 70;
    center = (float)(g->video_width / 2);
    r->win.x = center;
    r->ko.x = center;
    r->fight.x = center;
    center = (float)(g->video_height / 2);
    r->win.y = center;
    r->ko.y = center;
    r->fight.y = center;
    strcpy(r->fight.text, "Fight!");
    strcpy(r->ko.text, "K.O");
    r->round_time = 0;
    r->fight_time = 0;
    r->ko_time = 0;
    r->win_time = 60;
    r->slow_time = 60;
    r->over_waittime = 0;
    r->over_hittime = 10;
    r->over_wintime = 45;
    r->over_time = 150;
    r->match_wins = 2;
    r->match_maxdrawgames = 1;
    Fight_ReadInt(ini, "match.wins", &r->match_wins);
    Fight_ReadInt(ini, "match.maxdrawgames", &r->match_maxdrawgames);
    Fight_ReadInt(ini, "start.waittime", &r->start_waittime);
    Fight_ReadInt(ini, "intro.time", &r->intro_time);
    Ini_Scanf(ini, "pos", "%i,%i", &r->pos[0], &r->pos[1]);
    SysElem_Read(&r->round_default, "round.default", ini);
    Fight_CollapsePercents(r->round_default.text);
    Fight_ReadInt(ini, "round.time", &r->round_time);
    r->round_sndtime = r->round_time;
    Fight_ReadInt(ini, "round.sndtime", &r->round_sndtime);
    for (i = 1; i <= 9; i++) {
        r->round_snd_group[i] = -1;
        sprintf(key, "round%i.snd", i);
        Ini_Scanf(ini, key, "%i,%i", &r->round_snd_group[i], &r->round_snd_number[i]);
        sprintf(key, "round%i", i);
        SysElem_Read(&r->round[i - 1], key, ini);
    }
    r->fight_snd[0] = -1;
    SysElem_Read(&r->fight, "fight", ini);
    Fight_ReadInt(ini, "fight.time", &r->fight_time);
    r->fight_sndtime = r->fight_time;
    Fight_ReadInt(ini, "fight.sndtime", &r->fight_sndtime);
    Ini_Scanf(ini, "fight.snd", "%i,%i", &r->fight_snd[0], &r->fight_snd[1]);
    Fight_ReadInt(ini, "ctrl.time", &r->ctrl_time);
    r->to_snd[0] = -1;
    r->dko_snd[0] = -1;
    r->ko_snd[0] = -1;
    SysElem_Read(&r->ko, "KO", ini);
    SysElem_Read(&r->dko, "DKO", ini);
    SysElem_Read(&r->to, "TO", ini);
    Fight_ReadInt(ini, "KO.time", &r->ko_time);
    r->ko_sndtime = r->ko_time;
    Fight_ReadInt(ini, "KO.sndtime", &r->ko_sndtime);
    Ini_Scanf(ini, "KO.snd", "%i,%i", &r->ko_snd[0], &r->ko_snd[1]);
    Ini_Scanf(ini, "DKO.snd", "%i,%i", &r->dko_snd[0], &r->dko_snd[1]);
    Ini_Scanf(ini, "TO.snd", "%i,%i", &r->to_snd[0], &r->to_snd[1]);
    /* Quirk kept: over.hittime is only read further down, so this adds its default (10). */
    r->ko_time += r->over_hittime;
    r->ko_sndtime += r->over_hittime;
    Fight_ReadInt(ini, "win.time", &r->win_time);
    SysElem_Read(&r->win, "win", ini);
    SysElem_Read(&r->win2, "win2", ini);
    SysElem_Read(&r->draw, "draw", ini);
    r->win_snd[0] = -1;
    r->draw_snd[0] = -1;
    r->lose_snd[0] = -1;
    Ini_Scanf(ini, "win.snd", "%i,%i", &r->win_snd[0], &r->win_snd[1]);
    Ini_Scanf(ini, "lose.snd", "%i,%i", &r->lose_snd[0], &r->lose_snd[1]);
    Ini_Scanf(ini, "draw.snd", "%i,%i", &r->draw_snd[0], &r->draw_snd[1]);
    Fight_ReadInt(ini, "slow.time", &r->slow_time);
    Fight_ReadInt(ini, "over.waittime", &r->over_waittime);
    Fight_ReadInt(ini, "over.hittime", &r->over_hittime);
    Fight_ReadInt(ini, "over.wintime", &r->over_wintime);
    Fight_ReadInt(ini, "over.time", &r->over_time);

    /* Win icons. */
    Log_Printf("[WinIcon]...");
    if (!Fight_SelectGroup(ini, "winicon", "Missing winicon info\n")) {
        return 0;
    }
    for (i = 0; i < 2; i++) {
        int player = i + 1;

        sprintf(key, "p%i.pos", player);
        Ini_Scanf(ini, key, "%i,%i", &w->pos_x[i], &w->pos_y[i]);
        sprintf(key, "p%i.iconoffset", player);
        Ini_Scanf(ini, key, "%i,%i", &w->iconoffset_x[i], &w->iconoffset_y[i]);
        sprintf(key, "p%i.bg0", player);
        SysElem_Read(&w->bg0[i], key, ini);
        sprintf(key, "p%i.counter", player);
        SysElem_Read(&w->counter[i], key, ini);
        for (j = 0; j < WIN_ICON_COUNT; j++) {
            sprintf(key, win_icons[j].key, player);
            SysElem_Read(&w->icon[i][win_icons[j].icon], key, ini);
        }
    }
    Fight_ReadInt(ini, "useiconupto", &w->useiconupto);
    if (w->useiconupto > 9) {
        w->useiconupto = 9;
    }
    Log_Printf("OK\n");
    Ini_Free(ini);

    Log_Printf("    Allocating explods...");
    g_game->explods = Explods_Create(g_game->explod_max, g_game->sprite_layer1);
    if (g_game->explods == NULL) {
        Error_Printf("Can't allocate explods\n");
        return 0;
    }
    g_game->sysexplods = Explods_Create(g_game->sysexplod_max, NULL);
    if (g_game->sysexplods == NULL) {
        Error_Printf("Can't allocate sysexplods\n");
        return 0;
    }
    Log_Printf("OK\n");
    return 1;
}

/* 0x0041D9B0: frees what Fight_Load loaded (the font loop uses Font_Free, inlined in the original). */
void Fight_Free(void)
{
    int i;

    for (i = 0; i < FIGHT_FONT_COUNT; i++) {
        Font *font = g_game->fight.fonts[i];

        if (font != g_game->font_small && font != NULL) {
            Font_Free(font);
        }
    }
    Anim_Free(g_game->fight.anim);
    SpriteSet_Free(g_game->fight.sff);
    Snd_Free(g_game->fight.common_snd);
    Snd_Free(g_game->fight.snd);
    SpriteSet_Free(g_game->fightfx_sff);
    Anim_Free(g_game->fightfx_anim);
    Explods_Free(g_game->sysexplods);
    Explods_Free(g_game->explods);
}

/* ------------------------------------------------------- game variables */

/*
 * 0x0041DAB0: creates the screen buffer, sprite decompression buffer, draw
 * queues and other per-game state. On failure everything is freed with
 * GameVars_Free (g_game becomes NULL) and 0 is returned.
 */
int GameVars_Init(void)
{
    GameVars *g = g_game;
#ifdef _WIN32
    __time64_t now;
#else
    /* POSIX has no __time64_t. time_t is 64-bit on every supported Linux
     * target, which is what the original gets from _time64(). */
    time_t now;
#endif
    FILE *fp;
    void *palgroups;

    g->team_variant = 0;
    g->compat_version[0] = 0x01010000;
    g->compat_version[1] = 0x01000000;
    g->compat_version[2] = 0x01010000;
    fp = fopen("_mugen__.tmp", "wb");
    if (fp != NULL) {
        g_game->cwd_writable = 1;
        fclose(fp);
        remove("_mugen__.tmp");
    }
    g = g_game;
    g->continue_reselect = 1;
    if (!g->safe_mode_opengl) {
        g->screen = Screen_CreateGame(g->depth, (int)g->game_coord[0], (int)g->game_coord[1]);
        g = g_game;
        if (g->screen == NULL) {
            GameVars_Free();
            Error_Printf("Can't create screen buffer.\n");
            return 0;
        }
    }
    Gfx_SetRenderTarget(g->screen, 0);
    g_gfxClear(0);
    g = g_game;
    g->render_target = g->screen;
    g_spriteDecompBuffer = DecompBuffer_Create(DecompBuffer_ConfigBytes(g->sprite_decompression_buffer_size));
    if (g_spriteDecompBuffer == NULL) {
        GameVars_Free();
        Error_Printf("Can't allocate sprite decompression buffer.\n");
        return 0;
    }
    g_game->sprite_layer1 = SpriteQueue_Create(g_game->layered_sprite_max);
    if (g_game->sprite_layer1 == NULL) {
        GameVars_Free();
        Error_Printf("Can't create priority sprites layer 1.\n");
        return 0;
    }
    g_game->anims = AnimSet_Create();
    if (g_game->anims == NULL) {
        GameVars_Free();
        Error_Printf("Can't create persistent animation array.\n");
        return 0;
    }
    g_game->afterimages = AfterImages_Create(g_game->afterimage_max);
    g = g_game;
    if (g->afterimages == NULL) {
        GameVars_Free();
        Error_Printf("Can't init afterimages.\n");
        return 0;
    }
    /* PORTABILITY FIX (64-bit): the original's 0xC is sizeof(PalGroups) while
     * a pointer is 4 bytes. On LP64 the struct is 16 bytes, so the hardcoded
     * size made Match_FreeAssets write past the allocation. sizeof() gives the
     * same 0xC on every 32-bit target. */
    palgroups = calloc(1, sizeof(PalGroups));
    if (palgroups == NULL) {
        g_outOfMemory = 1;
    }
    g->palgroups = palgroups;
    if (palgroups == NULL) {
        GameVars_Free();
        Error_Printf("Can't create palgroup array.\n");
        return 0;
    }
    if (!IntArray_Init(&g->key_codes, 0x20)) {
        GameVars_Free();
        return 0;
    }
    g = g_game;
    g->vretrace_on = g->vretrace;
    g->hud_enabled = 1;
    strcpy(g->motif_file, "system.def");
    strcpy(g->motif_dir, "data/");
    g->camera_offset_y = 0.0f;
    g->camera_offset_x = 0.0f;
    g->camera_y = 0.0f;
    g->frame_skip = -1;
    g->players_last = -1;
    g->camera_x = 0.0f;
    g->helper_slots = g->helper_max;
    g->camera_zoom = 1.0f;
    g->frames = 0;
    g->skip_draw = 0;
    g->frame_skip_count = 0;
    g->camera_y_base = 0;
    g->unused_12378[0] = 1;
    g->unused_12378[1] = 1;
    g->unused_12378[2] = 0;
    g->unused_12378[3] = 0;
    g->unused_1216C = 4;
    g->player_slots = g->helper_max + 4;
    g->player_sides[0] = 1;
    g->player_sides[1] = 2;
    now = time(NULL);
    g_game->time_seed = (unsigned int)now;
    srand((unsigned int)now);
    Rng_Seed(g_game->session_seed_arg);
    g = g_game;
    g->keep_sources = 1;
    g->clipboard_lines = 0x10;
    g->clipboard = g_log != NULL ? g_log->mirror : NULL;
    return 1;
}

/* 0x0041DE60: the two built-in fonts; a failure is reported as a font library error. */
int System_LoadFonts(void)
{
    g_game->font_small = Font_Load("font/f-4x6.def", 0);
    if (g_game->font_small == NULL) {
        g_libraryError = LIBERR_FONT;
        Error_Printf("Error loading f-4x6.def\n");
        return 0;
    }
    g_game->font_medium = Font_Load("font/f-6x9.def", 0);
    if (g_game->font_medium == NULL) {
        g_libraryError = LIBERR_FONT;
        Error_Printf("Error loading f-6x9.def\n");
        return 0;
    }
    return 1;
}

/*
 * 0x0041DEE0: unloads the match and frees the game variables (g_game becomes
 * NULL). Font_Free, AnimSet_Free, SpriteQueue_Free and TextRing_Free were
 * inlined in the original; they free the same blocks in the same order.
 *
 * Port fix: tolerates a game that was never fully initialised, because
 * Error_Exit reaches it from a failed start-up -- see the guard on
 * Match_FreeAssets below.
 */
void GameVars_Free(void)
{
    GameVars *g;
    DecompBuffer *buf;

    if (g_game == NULL) {
        return;
    }
    Log_Printf("Unloading match assets\n");
    /*
     * Fix (port change): skip the palette-group teardown when GameVars_Init
     * never ran. Error_Exit calls this function when start-up failed -- a
     * rejected video mode, a font that would not load -- and every one of
     * those failures happens before GameVars_Init allocates g_game->palgroups
     * (it runs after video and font setup, System_Init). Match_FreeAssets
     * dereferences that pointer unguarded, so the process died with SIGSEGV
     * while it was reporting the error and the user never saw the dialog. The
     * Vita port hit the same fault and skipped GameVars_Free entirely (see
     * src/error.c, MUGEN_VITA_GL); guarding this one call keeps the rest of
     * the teardown, which is what releases the video surface, the fonts and
     * the game struct of the half-built game.
     *
     * The palgroups free further down already tests for NULL, so the original
     * author knew the pointer can be absent here: only this earlier use of it
     * was missed.
     */
    if (g_game->palgroups != NULL) {
        Match_FreeAssets();
    }
    Players_ReleaseSlots();
    Players_Free();
    Stage_Unload(&g_game->stage);
    g = g_game;
    g->match_loaded = 0;
    if (g->options_font != g->font_medium && g->options_font != NULL) {
        Font_Free(g->options_font);
        g = g_game;
    }
    if (g->font_small != NULL) {
        Font_Free(g->font_small);
        g = g_game;
    }
    if (g->font_medium != NULL) {
        Font_Free(g->font_medium);
        g = g_game;
    }
    if (g->key_codes.data != NULL) {
        free(g->key_codes.data);
    }
    memset(&g->key_codes, 0, sizeof(g->key_codes));
    if (g->palgroups != NULL) {
        free(g->palgroups);
    }
    AfterImages_Free(g->afterimages);
    AnimSet_Free(g_game->anims);
    SpriteQueue_Free(g_game->sprite_layer1);
    buf = g_spriteDecompBuffer;
    if (buf != NULL) {
        if (buf->data != NULL) {
            free(buf->data);
            buf->data = NULL;
        }
        free(buf);
        g_spriteDecompBuffer = NULL;
    }
    if (g_game->screen != NULL) {
        SpriteSet *screen = g_game->screen;

        if (g_renderTarget == screen) {
            Gfx_SetRenderTarget(NULL, 0);
            g_renderTarget = NULL;
            g_renderTargetSprite = 0;
        }
        SpriteSet_Free(screen);
    }
    g = g_game;
    TextRing_Free(g->error_text);
    BgmSettings_Free(g->music_settings);
    free(g);
    g_game = NULL;
}

/* 0x0041E170: count afterimage buffers keyed (0, index), or NULL. */
KeyedArray *AfterImages_Create(int count)
{
    AfterImage ai;
    KeyedArray *list;
    int i;

    list = KeyedArray_Create(count, sizeof(AfterImage));
    if (list == NULL) {
        return NULL;
    }
    for (i = 0; i < count; i++) {
        memset(&ai, 0, sizeof(ai));
        if (!AfterImage_Init(&ai)) {
            AfterImages_Free(list);
            return NULL;
        }
        KeyedArray_Add(list, &ai, 0, i);
    }
    return list;
}

/* 0x0041E1E0: frees the buffers and the list (KeyedArray_Free inlined in the original). */
void AfterImages_Free(KeyedArray *list)
{
    int i;

    if (list == NULL) {
        return;
    }
    for (i = 0; i < list->capacity; i++) {
        int slot = KeyedArray_Find(list, 0, i);

        if (slot != -1) {
            AfterImage *ai = (AfterImage *)(list->data + list->elem_size * slot);

            if (ai != NULL) {
                if (ai->frames != NULL) {
                    SpriteShader_ClearAfterImages(ai);
                    free(ai->frames);
                }
                memset(ai, 0, sizeof(*ai));
            }
        }
    }
    KeyedArray_Free(list);
}

/* ------------------------------------------------------------ window focus */

/*
 * BGM commands carry two words of data; the focus handlers only fill the
 * first one, so the second is whatever was on the stack (as in the original).
 */

/* 0x0041E280: mutes sound effects and pauses or mutes the BGM as configured ([Misc] *BackgroundMode). */
void System_OnFocusLost(int gained)
{
    GameVars *g = g_game;

    g->window_active = 0;
    if (g->sfx_background_mode == SFX_BG_MUTE) {
        int was_muted = g_sndMuted;

        g_sndMuted = 1;
        if (!was_muted) {
            Mix_Volume(-1, 0);
            g = g_game;
        }
    }
    if (g_bgmInitialized) {
        int time = g_bgmGetHandle();
        int data[2];

        BGM_MUTEX_LOCK();
        switch (g_bgmBackgroundMode) {
        case BGM_BG_PAUSE:
            if (!(g_bgmStream->flags & BGM_STREAM_PAUSED)) {
                data[0] = BGM_STREAM_PAUSED;
                Bgm_QueueCommand(time, data, BGM_CMD_PAUSE, 0);
                g_bgmBackgroundChanged = 1;
            }
            break;
        case BGM_BG_MUTE:
            if (g_bgmMuted == 0) {
                data[0] = 1;
                Bgm_QueueCommand(time, data, BGM_CMD_MUTE, 0);
                g_bgmBackgroundChanged = 1;
            }
            break;
        }
        BGM_MUTEX_UNLOCK();
        g = g_game;
    }
    if (g->pause_on_defocus) {
        g->defocus_paused = 1;
    }
}

/* 0x0041E370: undoes System_OnFocusLost and resynchronises the keyboard state. */
void System_OnFocusGained(int gained)
{
    g_game->window_active = 1;
    Keyboard_SyncState();
    Input_ResetState();
    if (g_game->sfx_background_mode == SFX_BG_MUTE) {
        int was_muted = g_sndMuted;

        g_sndMuted = 0;
        if (was_muted && g_sndActive == 1) {
            Sound_RestoreVolumes();
        }
    }
    if (g_bgmInitialized) {
        int time = g_bgmGetHandle();
        int data[2];

        BGM_MUTEX_LOCK();
        switch (g_bgmBackgroundMode) {
        case BGM_BG_PAUSE:
            if (g_bgmStream->flags & BGM_STREAM_PAUSED) {
                data[0] = BGM_STREAM_PAUSED;
                Bgm_QueueCommand(time, data, BGM_CMD_RESUME, 0);
                g_bgmBackgroundChanged = 1;
            }
            break;
        case BGM_BG_MUTE:
            if (g_bgmMuted != 0) {
                Bgm_QueueMute(0, time);
                g_bgmBackgroundChanged = 1;
            }
            break;
        }
        BGM_MUTEX_UNLOCK();
    }
    if (g_game->pause_on_defocus && g_pauseToggled == 0) {
        g_game->defocus_paused = 0;
    }
}

/* 0x0041E470: the number of frames run (the BGM thread's clock, g_bgmGetHandle). */
int Game_GetFrameCount(void)
{
    return (int)g_game->frames;
}
