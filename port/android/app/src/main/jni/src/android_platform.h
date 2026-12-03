#ifndef MUGEN_ANDROID_PLATFORM_H
#define MUGEN_ANDROID_PLATFORM_H

#ifdef MUGEN_GLES
#include <glad.h>
#endif
#include <SDL.h>
#if SDL_MAJOR_VERSION != 2
#error Android requires the native SDL2 headers
#endif
#ifdef MUGEN_VITA_GL
#error Android cannot use the Vita renderer
#endif

/* Native SDL2 engine operations; no SDL 1.2 aliases, flags or fake types.
 * Video operations run on the SDL main thread. */
SDL_Surface *Android_CreateDisplay(int width, int height, int depth, int keep_aspect);
#ifdef MUGEN_GLES
/* GLES presentation path; see android_video.c for the window ownership rule. */
SDL_Surface *Android_CreateDisplayGL(int width, int height, int depth, int keep_aspect);
int Android_GLPresent(void);
void Android_GLDrawableSize(int *w, int *h);
/* Context loss (RENDERING_PLAN 12.6): rebuild after Android destroyed it. */
int Android_GLRecreateContext(void);
int Android_GLContextValid(void);
/* Test hook: destroy the context as Android would (loss simulation). */
int Android_GLForceContextLoss(void);
/* Tears the GL window and context down for the System fallback. */
void Android_DestroyGLContext(void);
/* Requests the GL -> System recovery after a failed context restore. */
void Android_RequestRendererFallback(void);
#endif
int Android_PresentFrame(void);
void Android_MarkDisplayDirty(SDL_Surface *surface);
void Android_SetBackground(int background);
void Android_ResetRenderer(void);
void Android_VideoQuit(void);
int Android_SetFullscreen(int fullscreen);
void Android_PadDeviceEvent(const SDL_Event *event);

/*
 * Select Game Folder support (android_main.c).
 *
 * ApplyChosenFolder opens the folder the marker names and chdir()s to it; main.c
 * calls it on a cold start, before Log_Init.
 *
 * A live switch is a three-step handshake, because the working directory is
 * process-wide and the UI thread must not move it out from under a running
 * game: RequestFolderRestart (UI thread) only records the path and the pending
 * flag, both under one mutex; the engine unwinds, and main.c then calls
 * TakeFolderRequest (engine thread), which consumes both together, followed by
 * teardown and OpenRequestedFolder, which opens the new tree exactly as a cold
 * start would.
 */
void Android_ApplyChosenFolder(void);
void Android_RequestFolderRestart(const char *path);
/* Consumes the pending request (path and pending flag) atomically. */
int Android_TakeFolderRequest(char *out, size_t out_size);
void Android_OpenRequestedFolder(const char *path);

/*
 * Port addition: the engine-facing check. Android_FolderRestartRequested is
 * the same query under the platform's own name; both are provided by
 * android_main.c, and globals.c supplies a weak Folder_RestartRequested for
 * the builds that do not include the Android platform layer.
 */
int Folder_RestartRequested(void);

#endif
