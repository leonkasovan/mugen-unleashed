// =============================================================================
// Android entry point for the mugen-unleashed port.
//
// The folder resolution, asset extraction and the folder-switch mailbox live
// in android_folder.c, which every ANDROID_PORT build compiles; only the entry
// point and the JNI export are Android-only and stay here.
// =============================================================================
#ifdef __ANDROID__

#include <android/log.h>
#include <jni.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Port fix: this translation unit must NOT see SDL_MAIN_HANDLED.
 *
 * The target defines it for the engine sources, where it is correct (they never
 * provide a main()). But SDL_main.h only renames main() to SDL_main() when
 * SDL_MAIN_HANDLED is undefined, and SDLActivity dlopen()s libmain.so and
 * dlsym()s "SDL_main" by name. With the define in force the exported symbol was
 * plain `main`, so the activity logged
 *
 *     nativeRunMain(): Couldn't find function SDL_main in library libmain.so
 *
 * and the process exited before the engine ran -- on every Android build since
 * SDL_MAIN_HANDLED was added to this target in f97752f. Undefining it here, and
 * only here, is what makes the entry point reachable again.
 */
#ifdef SDL_MAIN_HANDLED
#undef SDL_MAIN_HANDLED
#endif
#include <SDL.h>
#include <SDL_main.h>

#include "android_platform.h"

#define ALOG_TAG "mugen"

/* The engine entry point, from src/main.c. That module is compiled for its
 * helpers too (Camera_GetX, Rng_Seed, ...), so its main() is renamed and called
 * from here instead of SDL_main. */
int Mugen_Main(int argc, char *argv[]);

/*
 * The real entry point.
 *
 * SDL_main.h renames the engine's main() to SDL_main, and SDL2's Java activity
 * calls this native entry after the library is loaded. Assets are extracted and
 * the working directory is moved before the engine sees anything, so every
 * relative path in mugen.cfg resolves exactly as it does on desktop.
 */
int main(int argc, char *argv[])
{
    SDL_SetMainReady();
    /*
     * M5: argv arrives from SDLActivity's Java side, which SDL2 has already
     * parsed from the intent. Discarding it meant an argument supplied by an
     * intent silently did nothing. It is kept as the base, and the `cmdline`
     * file below is appended to it, so a device-local override is still possible
     * without rebuilding.
     */

    /*
     * The accelerometer must not be a joystick.
     *
     * SDL defaults SDL_ACCELEROMETER_AS_JOYSTICK to on, which adds a phantom
     * "Android Accelerometer" joystick at slot 0 on every device. Nothing in
     * this engine reads it, but it still consumes a player slot: the on-screen
     * virtual controller (TouchControllerOverlay) then attached to slot 1 and
     * played as player 2. Turn it off so the first real controller -- virtual
     * or physical -- is player 1. Must be set before SDL_Init.
     */
    SDL_SetHint(SDL_HINT_ACCELEROMETER_AS_JOYSTICK, "0");
    if (SDL_Init(0) != 0) {
        __android_log_print(ANDROID_LOG_ERROR, ALOG_TAG, "SDL_Init(0): %s", SDL_GetError());
    }
    /*
     * The working directory and the extracted tree are settled by
     * Android_ApplyChosenFolder(), which the engine's main() calls before
     * System_Init -- it has to happen there because that is where a chosen
     * folder takes effect, and doing it in both places ran the extraction
     * twice with the second run in a directory that no longer had the payload.
     */

    /*
     * The engine's own command line. It parses -nosound, -rounds, -p1 ... exactly
     * as on desktop; passing none is the normal case.
     *
     * A file called "cmdline" in the data directory lets a user add options
     * without rebuilding -- useful on a device, where there is no shell. It is
     * NO LONGER read here: this runs before the chosen folder is opened, so the
     * handle resolved against whatever directory the process started in and the
     * selected tree's cmdline was silently ignored. The engine reads it in
     * Mugen_Main, immediately after the tree is open, and re-reads it on every
     * folder switch.
     */
    {
        static char *android_argv[32];
        int android_argc = 0;
        int i;

        /* SDL's arguments first (argc includes argv[0]). */
        for (i = 0; i < argc && android_argc < 30; i++) {
            if (argv[i] != NULL) {
                android_argv[android_argc++] = argv[i];
            }
        }
        if (android_argc == 0) {
            android_argv[android_argc++] = argv[0] != NULL ? argv[0] : (char *)"mugen";
        }
        android_argv[android_argc] = NULL;
        __android_log_print(ANDROID_LOG_INFO, ALOG_TAG, "engine starting, %d argument(s)", android_argc);
        return Mugen_Main(android_argc, android_argv);
    }
}

/*
 * JNI exports.
 *
 * The engine entry point needs none: SDLActivity dlopen()s libmain.so and
 * dlsym()s "SDL_main" (getMainFunction() in SDLActivity.java), so main() above
 * is reached by name. An earlier revision exported an empty
 * Java_org_libsdl_app_SDLActivity_nativeInit for a symbol SDLActivity does not
 * define; it has been removed.
 *
 * "Select Game Folder" does need one, because the player can pick a folder while
 * the engine is running and the choice has to reach a process that is already
 * past the point where its working directory was decided.
 */
JNIEXPORT void JNICALL
Java_org_libsdl_app_SDLActivity_nativeApplyGameFolder(JNIEnv *env, jclass cls, jstring path)
{
    const char *chars = NULL;

    if (path != NULL) {
        chars = (*env)->GetStringUTFChars(env, path, NULL);
    }
    if (chars != NULL) {
        Android_RequestFolderRestart(chars);
        (*env)->ReleaseStringUTFChars(env, path, chars);
    }
}
#endif /* __ANDROID__ */
