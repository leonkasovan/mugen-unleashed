/* mugen-unleashed: renders decoded video through the GL and System sprite paths. */
#ifdef MUGEN_VIDEO_BG
#include "mugen.h"
#include "video_bg.h"
#include "video_bg_render.h"

struct VideoBgLayer {
    VideoBg *video;
    SpriteSet *set;
#if !defined(ANDROID_PORT) || defined(MUGEN_GLES)
    GlTex *texture;
    unsigned uploaded;
    int width, height;
#endif
};

int VideoBgLayer_IsType(const char *type)
{
    return type && Str_StartsWithI(type, "video") && strlen(type) == 5;
}

/*
 * Port addition: give FFmpeg and File_Exists the same string.
 *
 * A DEF may spell an asset path with Windows separators ("video\intro.webm").
 * Compat_Fopen translates those for POSIX, so File_Exists finds the file, but
 * VideoBg_Open hands the path to FFmpeg verbatim -- and FFmpeg on POSIX treats
 * '\' as an ordinary filename character, so the file it cannot open is one the
 * check just reported as present (a real file misreported as undecodable).
 * Normalising once here keeps the open, the diagnostic and the platform file
 * API in agreement. Windows keeps its native form: FFmpeg accepts both there,
 * and this leaves the reference build byte-for-byte unchanged.
 */
static void VideoBg_NormalizePath(char *path)
{
#ifndef _WIN32
    for (; *path != '\0'; ++path) {
        if (*path == '\\') {
            *path = '/';
        }
    }
#else
    (void)path;
#endif
}

struct VideoBgLayer *VideoBgLayer_Open(Ini *ini, const char *dir)
{
    const char *file = Ini_GetValue(ini, "path");
    const char *loop = Ini_GetValue(ini, "loop");
    char path[0x208];
    if (file == NULL) {
        Log_Printf("  Video background without a path (needs \"path = <file>.webm\")\n");
        return NULL;
    }
    if (*file == '\0') {
        Log_Printf("  Video background with an empty path\n");
        return NULL;
    }
    if (strlen(file) + strlen(dir) + 2 > sizeof(path)) {
        Log_Printf("  Video background path too long: %s\n", file);
        return NULL;
    }
    Path_Join(file, dir, path);
    VideoBg_NormalizePath(path);
    struct VideoBgLayer *layer = calloc(1, sizeof(*layer));
    if (!layer)
        return NULL;
    layer->video = VideoBg_Open(path, loop && (!strcmp(loop, "1") || Str_StartsWithI(loop, "true")));
    layer->set = SpriteSet_Create(1, 0);
    Sprite sprite = {0};
    sprite.bpp = 32;
    sprite.format = SPRITE_FORMAT_TEXTURE;
    sprite.pal_index = -1;
    sprite.scale_x = sprite.scale_y = 1;
    if (!layer->video) {
        /*
         * Port addition: say why. A stage or storyboard with an unreadable
         * video layer used to fail the whole file load with only "Loading
         * BG..." in mugen.log; the one explanation went to MatchLog_Printf,
         * which writes to the match log (-log) and that is never opened here.
         * `path` is resolved against the DEF's own directory, so a clip
         * sitting in video/ needs "path = ../video/<name>.webm".
         */
        if (File_Exists(path)) {
            Log_Printf("  Video background %s: cannot decode (WebM VP8/VP9 expected)\n", path);
        } else {
            Log_Printf("  Video background %s not found (path is relative to the file that names it)\n", path);
        }
        VideoBgLayer_Close(layer);
        return NULL;
    }
    if (!layer->set || !SpriteSet_AddSprite(layer->set, &sprite, 0, 0)) {
        /* Distinct from a decode failure: the clip opened, the draw sprite did not. */
        Log_Printf("  Video background %s: cannot allocate the draw sprite\n", path);
        VideoBgLayer_Close(layer);
        return NULL;
    }
    return layer;
}

void VideoBgLayer_Close(struct VideoBgLayer *layer)
{
    if (!layer)
        return;
    VideoBg_Close(layer->video);
    if (layer->set)
        SpriteSet_Free(layer->set);
#if !defined(ANDROID_PORT) || defined(MUGEN_GLES)
    if (layer->texture)
        GlTex_Free(layer->texture);
#endif
    free(layer);
}

void VideoBgLayer_Reset(struct VideoBgLayer *layer)
{
    /* Port fix: report a failed rewind instead of leaving a frozen layer. */
    if (layer != NULL && !VideoBg_Reset(layer->video)) {
        Log_Printf("video: rewind failed; disabling this background layer\n");
        VideoBg_Close(layer->video);
        layer->video = NULL;
    }
}

void VideoBgLayer_Draw(struct VideoBgLayer *layer, int ticks, float x, float y)
{
    int w, h;
    unsigned serial;
    /* Bg_Tick runs before the first draw. WebM timestamps are rounded to milliseconds. */
    int64_t elapsed = ticks > 0 ? (int64_t)(ticks - 1) * 1000000 / 60 : 0;
    const uint8_t *pixels;
    if (layer->video == NULL)
        return;
    pixels = VideoBg_Frame(layer->video, elapsed + 500,
                                         g_targetWidth, g_targetHeight, &w, &h, &serial);
    if (!pixels)
        return;
    Sprite *sprite = KeyedArray_Get(layer->set->sprites, 0, 0);
    if (sprite->rows && (sprite->w != w || sprite->h != h)) {
        free(sprite->rows);
        sprite->rows = NULL;
        sprite->owns_rows = 0;
    }
    sprite->w = w;
    sprite->h = h;
    DrawParams dp = {0};
    dp.flags = DRAW_POS | DRAW_SCALE;
    dp.x = (g_targetWidth - w) * 0.5f + x;
    dp.y = (g_targetHeight - h) * 0.5f + y;
    dp.scale_x = dp.scale_y = dp.scale2_x = dp.scale2_y = 1;
    dp.top_stretch = dp.bottom_stretch = dp.width_ratio = dp.alpha_src = 1;
#if !defined(ANDROID_PORT) || defined(MUGEN_GLES)
    if (g_renderMode == RENDER_OPENGL) {
        if (!layer->texture)
            layer->texture = GlTex_Create();
        if (!layer->texture)
            return;
        if (!layer->texture->id || layer->uploaded != serial || layer->width != w || layer->height != h) {
            if (!GlTex_UploadRGBA(h, w, layer->texture, pixels))
                return;
            layer->uploaded = serial;
            layer->width = w;
            layer->height = h;
        }
        sprite->format = SPRITE_FORMAT_TEXTURE;
        sprite->pixels = layer->texture;
        Sprite_DrawGL(layer->set, 0, &dp);
        return;
    }
#endif
    /* System and OpenGLScreen draw to a software target. The frame is
     * borrowed only for this immediate draw. */
    sprite->format = SPRITE_FORMAT_RAW;
    if (!sprite->rows && !Sprite_InitRows(sprite))
        return;
    sprite->pixels = (void *)pixels;
    Sprite_DrawSoft(layer->set, 0, &dp);
    sprite->pixels = NULL;
}
#endif
