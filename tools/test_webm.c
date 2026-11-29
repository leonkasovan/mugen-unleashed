/* Exercise the pinned decoder with a local VP8/VP9 fixture, including reset. */
#include "mugen.h"
#include "video_bg.h"
#include "video_bg_render.h"

static int WaitForColour(VideoBg *video, int64_t time, int blue)
{
    for (int i = 0; i < 3000; ++i) {
        int w, h;
        unsigned serial;
        const uint8_t *rgba = VideoBg_Frame(video, time, 48, 48, &w, &h, &serial);
        if (rgba) {
            if (w != 48 || h != 24 || !serial)
                return 0;
            if (rgba[blue ? 2 : 0] > 200 && rgba[blue ? 0 : 2] < 30 && rgba[3] == 255)
                return 1;
        }
        SDL_Delay(1);
    }
    return 0;
}

static int TestSystemDraw(struct VideoBgLayer *layer, int size, int mode)
{
    g_renderMode = mode;
    SpriteSet *target = Screen_Create(16, size, size);
    int ok = 0;
    if (!target)
        return 0;
    if (Gfx_SetRenderTarget(target, 0)) {
        SDL_Surface *surface = SpriteSet_GetSurface(target, 0);
        SDL_FillRect(surface, NULL, 0);
        for (int i = 0; i < 3000; ++i) {
            VideoBgLayer_Draw(layer, 1, 0, 0);
            const uint8_t *base = surface->pixels;
            const uint16_t *row = (const uint16_t *)(base + surface->pitch * (size / 2));
            if (row[size / 2] != 0) {
                /* An opaque red centre and a black letterbox margin. */
                ok = row[size / 2] >= 0xe800 && (row[size / 2] & 0x7ff) == 0 &&
                     ((const uint16_t *)base)[size / 2] == 0;
                break;
            }
            SDL_Delay(1);
        }
        Gfx_SetRenderTarget(NULL, 0);
    }
    SpriteSet_Free(target);
    return ok;
}

int main(int argc, char **argv)
{
    if (argc != 4) {
        fprintf(stderr, "usage: %s red-then-blue.webm layer.def asset-directory\n", argv[0]);
        return 2;
    }
    SDL_SetMainReady();
    if (SDL_Init(0) < 0)
        return 2;
    VideoBg *video = VideoBg_Open(argv[1], 0);
    int ok = video && WaitForColour(video, 0, 0) && WaitForColour(video, 1500000, 1);
    if (ok) {
        VideoBg_Reset(video);
        ok = WaitForColour(video, 0, 0);
    }
    VideoBg_Close(video);
    video = ok ? VideoBg_Open(argv[1], 1) : NULL;
    ok = video && WaitForColour(video, 1500000, 1) && WaitForColour(video, 2000000, 0);
    VideoBg_Close(video);
    if (!ok)
        fprintf(stderr, "WebM decode, aspect fit, reset or loop failed: %s\n", argv[1]);
    if (ok) {
        Ini *ini = Ini_Open(argv[2]);
        struct VideoBgLayer *layer = ini && Ini_FindGroup(ini, "BG Test") >= 0
            ? VideoBgLayer_Open(ini, argv[3]) : NULL;
        if (ini)
            Ini_Free(ini);
        g_videoSurface = SDL_CreateRGBSurfaceWithFormat(0, 48, 48, 16, SDL_PIXELFORMAT_RGB565);
        ok = layer && g_videoSurface && TestSystemDraw(layer, 48, RENDER_SYSTEM) &&
             TestSystemDraw(layer, 32, RENDER_OPENGL_SCREEN);
        VideoBgLayer_Close(layer);
        SDL_FreeSurface(g_videoSurface);
        if (!ok)
            fprintf(stderr, "WebM software sprite draw/resize failed: %s\n", argv[1]);
    }
    SDL_Quit();
    return !ok;
}
