/*
 * Sprites and sprite sets (original module 0x4650A0-0x4661DE): creating
 * sprites from raw, compressed or surface data (uploaded as OpenGL textures
 * with the GL renderers), the (group, number) containers of sprites and
 * palettes that SFF files are loaded into, and the sprite drawing entry
 * points, which dispatch to the OpenGL renderer or to the software one.
 */
#include "mugen.h"
#ifdef MUGEN_PS5
#include "load_profile.h"
#endif
#include "sffatlas.h"
#include <limits.h>
#ifdef MUGEN_GLES
#include "gles_render.h"
#elif !defined(ANDROID_PORT)
#include "glrender.h"
#endif

#define SPRITE_LOG_ERROR    1
#define SPRITE_LOG_WARNING  5

/* The sprite in slot index of a set. */
static Sprite *Sprite_At(const SpriteSet *set, int index)
{
    return KeyedArray_At(set->sprites, index);
}

static Palette *Palette_At(const KeyedArray *palettes, int index)
{
    return KeyedArray_At(palettes, index);
}

/* Video memory of an OpenGL texture object (GlTex_*): its size field. A typed
 * member access rather than the original's +0x18 read, so it keeps working if
 * GlTex ever grows a pointer; 0x18 on the 32-bit reference (gfx.h,
 * MUGEN_ASSERT_SIZE 0x1C). */
static unsigned int GlTex_Size(const void *tex)
{
    return ((const GlTex *)tex)->size;
}

/*
 * Downscale factor that makes a side of size pixels fit max_size: the next
 * power of two of size, divided by max_size.
 *
 * Port addition: the GL streaming cache (glrender.c) applies this same recipe
 * to an image it downscales on first use, so the two must agree.
 */
int Sprite_TextureStep(int size, int max_size)
{
    unsigned int v = (unsigned int)size - 1;

    v |= v >> 1;
    v |= v >> 2;
    v |= v >> 4;
    v |= v >> 8;
    v |= v >> 16;
    if (v != 0) {
        v++;
    }
    return (int)(v / (unsigned int)max_size);
}

/*
 * Port addition (SFF memory plan, P0/C1): whether two GL cache records describe
 * the same image. Kept in one place so the desktop and GLES streaming caches
 * cannot drift apart on the point that matters: the identity is the source
 * span and the decode format, not the address the decoder happened to use.
 */
int SpriteTexKey_Matches(const void *source_a, int format_a, int w_a, int h_a, int bpp_a,
                         const void *source_b, int format_b, int w_b, int h_b, int bpp_b)
{
    return source_a == source_b && format_a == format_b &&
           w_a == w_b && h_a == h_b && bpp_a == bpp_b;
}

/*
 * Port addition (SFF memory plan, P1/C3): the size of a set's encoded data
 * block. SpriteSet has no field for it, and SpriteSet_MemUse left it out, so
 * the log under-reported every SFF v2 set by its whole ldata size. The table is
 * keyed by the set's own allocation, which never moves (unlike the sprite
 * array, which KeyedArray_Grow reallocates). SpriteSet_Free drops the entry.
 */
typedef struct SpriteSetDataSize {
    const SpriteSet *set;
    size_t bytes;
} SpriteSetDataSize;

static SpriteSetDataSize *g_setDataSizes;
static int g_setDataSizeCount;
static int g_setDataSizeCapacity;

void SpriteSet_SetDataSourceSize(const SpriteSet *set, size_t bytes)
{
    int i;

    if (set == NULL) {
        return;
    }
    for (i = 0; i < g_setDataSizeCount; i++) {
        if (g_setDataSizes[i].set == set) {
            g_setDataSizes[i].bytes = bytes;
            return;
        }
    }
    if (g_setDataSizeCount == g_setDataSizeCapacity) {
        int capacity = g_setDataSizeCapacity == 0 ? 32 : g_setDataSizeCapacity * 2;
        SpriteSetDataSize *grown = realloc(g_setDataSizes, (size_t)capacity * sizeof(*grown));

        if (grown == NULL) {
            return;
        }
        g_setDataSizes = grown;
        g_setDataSizeCapacity = capacity;
    }
    g_setDataSizes[g_setDataSizeCount].set = set;
    g_setDataSizes[g_setDataSizeCount].bytes = bytes;
    g_setDataSizeCount++;
}

size_t SpriteSet_GetDataSourceSize(const SpriteSet *set)
{
    int i;

    for (i = 0; i < g_setDataSizeCount; i++) {
        if (g_setDataSizes[i].set == set) {
            return g_setDataSizes[i].bytes;
        }
    }
    return 0;
}

static void SpriteSet_ForgetDataSourceSize(const SpriteSet *set)
{
    int i;

    for (i = 0; i < g_setDataSizeCount; i++) {
        if (g_setDataSizes[i].set == set) {
            g_setDataSizes[i] = g_setDataSizes[g_setDataSizeCount - 1];
            g_setDataSizeCount--;
            return;
        }
    }
}

/*
 * 0x004650A0: sets up spr from w x h pixels of bpp bits in data (size bytes,
 * stored in format), with x, y as axis. Flags (SPRITE_INIT_*):
 * - DECODE: compressed formats 2..12 are decoded into a new buffer (their
 *   data starts with the decoded size); the sprite becomes raw;
 * - with an OpenGL renderer, raw sprites go into a texture unless
 *   NO_TEXTURE is set; sprites larger than the maximum texture size are
 *   downscaled first and scale_x/scale_y keep the factors;
 * - otherwise the sprite keeps data (taking ownership with OWN) or a copy of
 *   it (COPY), and gets a row offset table.
 * With OWN the data is freed when it is not kept (also on most errors).
 *
 * Fix: reject unsupported codecs and malformed compressed input before decoding.
 * Quirks kept: a failed COPY allocation leaks owned data, and sprites with no rows (h == 0) fail
 * in Sprite_InitRows after it allocated the row table.
 */
int Sprite_Init(unsigned int flags, Sprite *spr, int format, void *data, size_t size, int w, int h, int bpp,
                int x, int y)
{
    int gl = g_renderMode == RENDER_MODE_GL || g_renderMode == RENDER_MODE_GL_ALT;
    float scale_x = 1.0f;
    float scale_y = 1.0f;
    int owns = (flags & SPRITE_INIT_OWN) != 0;
    int copy = flags & SPRITE_INIT_COPY;
    int texture = 0;

    memset(spr, 0, sizeof(Sprite));
    spr->scale_y = 1.0f;
    spr->scale_x = 1.0f;
    spr->pal_index = -1;
    spr->format = format;
    if ((flags & SPRITE_INIT_DECODE) && format >= SPRITE_FORMAT_DECODE_MIN && format <= SPRITE_FORMAT_DECODE_MAX) {
        size_t out_size;
        void *out;

        /* Fix: validate both compressed input and decoded extent before dispatch. */
        if (w <= 0 || h <= 0 || bpp <= 0 || bpp > 32 ||
            (size_t)w > SIZE_MAX / (size_t)h / (size_t)((bpp + 7) / 8) ||
            !Sprite_ValidateCompressed(data, size, format,
                (size_t)w * (size_t)h * (size_t)((bpp + 7) / 8))) {
            if (owns) free(data);
            return 0;
        }
        out_size = (size_t)w * (size_t)h * (size_t)((bpp + 7) / 8);
        out = malloc(out_size);

        if (out == NULL) {
            if (owns) {
                free(data);
            }
            return 0;
        }
#ifdef MUGEN_PS5
        uint64_t decode_started = MugenPs5_LoadTick();
#endif
        int decoded = g_spriteDecoders[format](data, size, out);
#ifdef MUGEN_PS5
        MugenPs5_LoadRecord(PS5_LOAD_DECODE, decode_started);
#endif
        /* Port addition: LZ4 (13) reports a status; -1 means the decode failed. */
        if (format == 13 && decoded < 0) {
            free(out);
            if (owns) {
                free(data);
            }
            return 0;
        }
        if (owns) {
            free(data);
        }
        data = out;
        size = out_size;
        owns = 1;
        copy = 0;
        format = SPRITE_FORMAT_RAW;
    }
    spr->format = format;

#if !defined(ANDROID_PORT) || defined(MUGEN_GLES)
    /*
     * M8: with the GLES backend the Android build has a real texture path, so
     * sprites become SPRITE_FORMAT_TEXTURE once and are drawn from that texture
     * instead of being re-uploaded on every frame -- the per-frame upload was
     * the reason the GLES path ran below 60 fps.
     */
    if (!(flags & SPRITE_INIT_NO_TEXTURE) && gl && format == SPRITE_FORMAT_RAW) {
        void *upload = data;
        void *scaled = NULL;
        int step_x = 1;
        int step_y = 1;
        int max_size;
        void *tex;
        int ok;

        texture = 1;
        max_size = g_renderMode == RENDER_MODE_GL ? g_glMaxTextureSize : SPRITE_MAX_TEXTURE_SIZE;
        if (w > max_size || h > max_size) {
            MatchLog_Printf(SPRITE_LOG_WARNING, "Sprite dimensions %ix%i exceed max texture size %ix%i.\n", w, h,
                            max_size, max_size);
            if (w > max_size) {
                step_x = Sprite_TextureStep(w, max_size);
            }
            if (h > max_size) {
                step_y = Sprite_TextureStep(h, max_size);
            }
            if (step_x < 1) {
                step_x = 1;
            }
            if (step_y < 1) {
                step_y = 1;
            }
            scaled = Sprite_Downscale(data, w, h, step_x, step_y, bpp);
            scale_x = (float)step_x;
            scale_y = (float)step_y;
            if (scaled == NULL) {
                MatchLog_Printf(SPRITE_LOG_ERROR, "Out of memory.\n");
                if (owns) {
                    free(data);
                }
                return 0;
            }
            upload = scaled;
        }
        spr->format = SPRITE_FORMAT_TEXTURE;
        tex = GlTex_Create();
        if (tex == NULL) {
            if (owns) {
                free(data);
            }
            if (scaled != NULL) {
                free(scaled);
            }
            return 0;
        }
        ok = GlTex_Upload2D(h / step_y, bpp, tex, upload, w / step_x);
        if (!ok) {
            if (scaled != NULL) {
                free(scaled);
            }
            if (owns) {
                free(data);
            }
            GlTex_Free(tex);
            return 0;
        }
#ifdef MUGEN_GLES
        /*
         * Keep the uploaded bytes as the texture's backing, so a context loss
         * can rebuild it: Sprite_Init releases the CPU pixels below, and without
         * a source to re-upload from the sprite would draw black after a
         * restore (the renderer still reports ready).
         *
         * Ownership transfers only on success, and exactly one pointer is
         * cleared per buffer actually handed over. The first version instead
         * freed the buffer it had just handed over and then let the cleanup
         * below free it again -- a double free for an owned caller buffer and
         * for a downscaled sprite, on both the desktop build and this failure
         * path.
         */
        {
            int upload_w = w / step_x;
            int upload_h = h / step_y;
            size_t bytes = (size_t)upload_w * (size_t)upload_h *
                           (size_t)(bpp <= 8 ? 1 : (bpp == 24 ? 3 : 4));
            void *backing;
            int from_ours;
            int registered;

            if (scaled != NULL) {
                backing = scaled;
                from_ours = 1;
            } else if (owns) {
                backing = data;
                from_ours = 1;
            } else {
                /* The caller keeps its copy, so hand over a private one. */
                backing = malloc(bytes);
                if (backing != NULL) {
                    memcpy(backing, upload, bytes);
                }
                from_ours = 0;
            }
            registered = (backing != NULL) &&
                         GlTex_SetBacking(tex, backing, bytes, upload_h, upload_w, bpp);
            if (!registered) {
                /* Nothing was transferred: release the private copy here, then
                 * let the single cleanup below free the original buffers and
                 * fail the load. A texture we cannot rebuild after a context
                 * loss is not worth keeping. */
                if (!from_ours && backing != NULL) {
                    free(backing);
                }
                if (scaled != NULL) {
                    free(scaled);
                }
                if (owns) {
                    free(data);
                }
                GlTex_Free(tex);
                return 0;
            }
            /* Ownership moved to the texture: clear only what was handed over,
             * so a downscaled owned sprite still frees its original. */
            if (backing == scaled) {
                scaled = NULL;
            }
            if (backing == data) {
                data = NULL;
            }
        }
#endif
        if (scaled != NULL) {
            free(scaled);
        }
        spr->pixels = tex;
        spr->owns_pixels = 1;
        spr->pixels_size = 4;
        if (owns && data != NULL) {
            free(data);
        }
    } else
#endif
    if (copy) {
        spr->pixels = calloc(1, size);
        if (spr->pixels == NULL) {
            return 0;
        }
        memcpy(spr->pixels, data, size);
        spr->owns_pixels = 1;
        spr->pixels_size = size;
    } else {
        spr->pixels = data;
        spr->owns_pixels = owns;
        spr->pixels_size = size;
    }

    spr->h = h;
    spr->w = w;
    spr->bpp = bpp;
    if (bpp <= 8) {
        spr->ncolors = 1 << (bpp & 31);
    }
    spr->x = x;
    spr->scale_x = spr->scale_x * scale_x;
    spr->y = y;
    spr->scale_y = spr->scale_y * scale_y;
    if (!texture && !Sprite_InitRows(spr)) {
        return 0;
    }
    return 1;
}

/*
 * 0x004654A0: releases what spr owns (pixels by format, row table) and
 * clears it. The pixels are dropped from the decoded sprite cache first.
 */
void Sprite_Free(Sprite *spr)
    {
    if (spr == NULL) {
        return;
    }
    if (spr->pixels != NULL) {
        SpriteCache_Remove(spr->pixels);
    }
    if (spr->owns_pixels && spr->pixels != NULL) {
        if (spr->format == SPRITE_FORMAT_SURFACE) {
            SDL_FreeSurface(spr->pixels);
#if !defined(ANDROID_PORT) || defined(MUGEN_GLES)
        } else if (spr->format == SPRITE_FORMAT_TEXTURE) {
            /* M8: the Android GLES backend has real render targets, so they
             * have to be released here too -- the gate used to skip this and
             * leaked a texture per screen change. */
            GlTex_Free(spr->pixels);
#endif
        } else {
            free(spr->pixels);
        }
    }
    if (spr->owns_rows && spr->rows != NULL) {
        free(spr->rows);
    }
    memset(spr, 0, sizeof(Sprite));
}

/*
 * 0x00465510: builds the table of row offsets in the pixel data. Returns the
 * number of rows, 0 when the table exists or cannot be allocated.
 */
int Sprite_InitRows(Sprite *spr)
{
    int offset = 0;
    int stride;
    int *rows;
    int i;

    if (spr->rows != NULL) {
        return 0;
    }
    rows = calloc(4, spr->h);
    if (rows == NULL) {
        return 0;
    }
    /*
     * Fix (port change): the original derived the stride from the width, which
     * assumes tightly packed rows. A surface-backed sprite lives in an
     * SDL_Surface whose pitch may include padding -- an odd-width RGB565
     * surface is padded to a 4-byte boundary -- so the row table pointed into
     * the middle of the previous row and software blitting came out shifted.
     * The 640x480 RGB565 display surface happens to be unpadded, which is why
     * this never showed there.
     */
    if (spr->format == SPRITE_FORMAT_SURFACE && spr->pixels != NULL) {
        stride = ((SDL_Surface *)spr->pixels)->pitch;
    } else {
        stride = ((spr->bpp + 7) >> 3) * spr->w;
    }
    spr->owns_rows = 1;
    for (i = 0; i < spr->h; i++) {
        rows[i] = offset;
        offset += stride;
    }
    spr->rows = rows;
    return spr->h;
}

/*
 * 0x00465570: makes spr use palette (group, number) of set, if it exists and
 * has as many colors as spr. set->palettes must exist.
 */
int SpriteSet_LinkPalette(SpriteSet *set, Sprite *spr, int group, int number)
{
    int index = KeyedArray_Find(set->palettes, group, number);

    if (index == -1 || Palette_At(set->palettes, index)->count != spr->ncolors) {
        return 0;
    }
    spr->pal_index = index;
    return 1;
}

/*
 * 0x004655B0: an empty set with room for the given numbers of sprites and
 * palettes (tables are only created for counts > 0). The set leaks when a
 * table cannot be created.
 */
SpriteSet *SpriteSet_Create(int sprite_count, int palette_count)
{
    SpriteSet *set = calloc(1, sizeof(SpriteSet));

    if (set == NULL) {
        g_outOfMemory = 1;
        return NULL;
    }
    if (sprite_count > 0) {
        set->sprites = KeyedArray_Create(sprite_count, sizeof(Sprite));
        if (set->sprites == NULL) {
            return NULL;
        }
    }
    if (palette_count > 0) {
        set->palettes = KeyedArray_Create(palette_count, sizeof(Palette));
        if (set->palettes == NULL) {
            return NULL;
        }
    }
    return set;
}

/* 0x00465610: adds a copy of spr as (group, number), growing the table when full. */
int SpriteSet_AddSprite(SpriteSet *set, const Sprite *spr, int group, int number)
{
    KeyedArray *list;

    if (set->sprites == NULL) {
        set->sprites = KeyedArray_Create(1, sizeof(Sprite));
        if (set->sprites == NULL) {
            return 0;
        }
    }
    list = set->sprites;
    if (list->count >= list->capacity && !KeyedArray_Grow(list, list->capacity + list->grow_step)) {
        return 0;
    }
    return KeyedArray_Add(list, spr, group, number) != -1;
}

/* 0x00465670: adds a copy of pal as (group, number), growing the table when full. */
int SpriteSet_AddPalette(SpriteSet *set, const Palette *pal, int group, int number)
{
    KeyedArray *list;

    if (set->palettes == NULL) {
        set->palettes = KeyedArray_Create(1, sizeof(Palette));
        if (set->palettes == NULL) {
            return 0;
        }
    }
    list = set->palettes;
    if (list->count >= list->capacity && !KeyedArray_Grow(list, list->capacity + list->grow_step)) {
        return 0;
    }
    return KeyedArray_Add(list, pal, group, number) != -1;
}

/*
 * 0x004656E0: frees the set, its palettes and (unless they are borrowed from
 * another set, whose reference count drops) its sprites. Returns 0 without
 * freeing anything while other sets borrow its sprites.
 */
int SpriteSet_Free(SpriteSet *set)
{
    if (set == NULL) {
        return 1;
    }
    if (set->refs > 0) {
        return 0;
    }
#ifdef MUGEN_GLES
    /* Port addition: the GLES renderer's streaming textures are keyed on the
     * sprite pixels this call is about to release. */
    Gles_OnSpriteSetFreed(set);
#elif !defined(ANDROID_PORT)
    /* Same for the desktop GL streaming cache: its keys are spans inside this
     * set's data block or its sprites' pixel buffers. Only this set's entries
     * are dropped -- the engine frees temporary render-target sets every frame
     * while sprites are scaled, and flushing the cache for those would defeat
     * it. */
    Gl_OnSpriteSetFreed(set);
#endif
    if (set->palettes != NULL) {
        Palette *pal;
        for (pal = KeyedArray_First(set->palettes); pal != NULL; pal = KeyedArray_Next(set->palettes)) {
            Pal_Free(pal);
        }
        KeyedArray_Free(set->palettes);
    }
    if (set->shared == NULL) {
        if (set->sprites != NULL) {
            Sprite *spr;
            for (spr = KeyedArray_First(set->sprites); spr != NULL; spr = KeyedArray_Next(set->sprites)) {
                Sprite_Free(spr);
            }
            KeyedArray_Free(set->sprites);
        }
        Sff3_Release(set);
        if (set->data != NULL) {
            free(set->data);
        }
    } else {
        set->shared->refs--;
    }
    SpriteSet_ForgetDataSourceSize(set);
    free(set);
    return 1;
}

/* 0x00465810: sprite (group, number) of set, or NULL. */
Sprite *SpriteSet_FindSprite(SpriteSet *set, int group, int number)
{
    return KeyedArray_Get(set->sprites, group, number);
}

/*
 * 0x00465840: palette in slot index of set, through the palette remapping
 * of the object being drawn (g_palRemapCur): the remapped palette is used
 * when it exists and has as many colors. Indices from count up are
 * rejected even when the slot is used.
 */
Palette *SpriteSet_GetPalette(SpriteSet *set, int index)
{
    KeyedArray *palettes;

    if (index < 0) {
        return NULL;
    }
    palettes = set->palettes;
    if (index >= palettes->count) {
        return NULL;
    }
    if (g_palRemapCur != NULL) {
        Palette *pal = Palette_At(palettes, index);
        Palette *found;
        int group = palettes->slots[index].key1;
        int number = palettes->slots[index].key2;
        int slot;

        PalRemap_Lookup(g_palRemapCur, group, number, &group, &number);
        slot = KeyedArray_Find(palettes, group, number);
        found = slot == -1 ? NULL : Palette_At(palettes, slot);
        if (pal != NULL) {
            if (found == NULL) {
                return Palette_At(set->palettes, index);
            }
            if (pal->count != found->count) {
                found = pal;
            }
        }
        if (found != NULL) {
            return found;
        }
    }
    return Palette_At(set->palettes, index);
}

/* 0x00465920: palette (group, number) of set, or NULL. */
Palette *SpriteSet_FindPalette(SpriteSet *set, int group, int number)
{
    if (set->palettes == NULL) {
        return NULL;
    }
    return KeyedArray_Get(set->palettes, group, number);
}

/* 0x00465950: SpriteSet_GetPalette, with the colors converted for the software renderer. */
Palette *SpriteSet_GetPaletteConverted(SpriteSet *set, int index)
{
    Palette *pal = SpriteSet_GetPalette(set, index);

    if (pal != NULL) {
        Pal_Convert(pal);
    }
    return pal;
}

/*
 * 0x00465970: the pixels of a sprite: the raw data, the pixels of an SDL
 * surface, or the decoded data of a compressed sprite from the sprite cache
 * (NULL when it is not available, and for textures).
 */
void *Sprite_GetPixels(SpriteSet *set, int sprite)
{
    Sprite *spr = Sprite_At(set, sprite);
    void *out = NULL;
    size_t stride;

    if (spr == NULL) {
        return NULL;
    }
    if (spr->format == SPRITE_FORMAT_ATLAS) return Sff3_Pixels(spr);
    if (spr->format == SPRITE_FORMAT_RAW) {
        return spr->pixels;
    }
    if (spr->format == SPRITE_FORMAT_SURFACE) {
        return ((SDL_Surface *)spr->pixels)->pixels;
    }
    if (spr->format < SPRITE_FORMAT_DECODE_MIN || spr->format > SPRITE_FORMAT_DECODE_MAX) {
        /* Fix (port change): a texture's pixels is a GlTex, whose first word is
         * the GL name; the old fall-through read that as a decoded size and
         * handed it to the decompression pool. */
        return NULL;
    }
    if (spr->pixels == NULL || spr->w <= 0 || spr->h <= 0) {
        return NULL;
    }
    /* Fix (port change, SFF memory plan C2): pass the extent this sprite
     * declared so the lazy decoder checks the encoded data against it. */
    stride = (size_t)((spr->bpp + 7) >> 3);
    if (stride == 0 || (size_t)spr->w > SIZE_MAX / (size_t)spr->h / stride) {
        return NULL;
    }
    SpriteCache_Acquire(spr->pixels, spr->format, (size_t)spr->pixels_size,
                        (size_t)spr->w * (size_t)spr->h * stride, &out);
    return out;
}

/* 0x004659D0: draws a sprite with the current renderer. */
void Sprite_Draw(SpriteSet *set, int sprite, const DrawParams *dp)
{
#if !defined(ANDROID_PORT) || defined(MUGEN_GLES)
    /*
     * M8: with the GLES backend compiled in, Android has a GPU drawer too, so
     * the gate that used to hide it (the Android build had no GL renderer) now
     * only applies to the plain Android build. System still routes to the
     * software rasterizer on both.
     */
    if (g_renderMode == RENDER_MODE_GL) {
        Sprite_DrawGL(set, sprite, dp);
    } else
#endif
    {
        Sprite_DrawSoft(set, sprite, dp);
    }
}

/*
 * 0x00465A00: draws a sprite with palette slot pal_index of its set instead
 * of its own, when the palette has as many colors.
 */
void Sprite_DrawWithPalette(SpriteSet *set, int sprite, int pal_index, const DrawParams *dp)
{
    Sprite *spr = Sprite_At(set, sprite);
    int saved = spr->pal_index;

    if (spr->ncolors == Palette_At(set->palettes, pal_index)->count) {
        spr->pal_index = pal_index;
    }
    Sprite_Draw(set, sprite, dp);
    spr->pal_index = saved;
}

/*
 * 0x00465A80: software renderer, 16-bit targets only. Paletted sprites go
 * to the software rasterizer; true-colour RAW sprites (SFF v2 PNG, 24-bit
 * PCX) go to the true-colour rasterizer (port addition -- the original left
 * these to the OpenGL renderer and dropped them here); SDL surface sprites
 * are blitted onto the render target surface, and only without scaling,
 * rotation, flipping or blending.
 */
void Sprite_DrawSoft(SpriteSet *set, int sprite, const DrawParams *dp)
{
    const Sprite *spr;
    const Sprite *target;

    if (g_targetBpp != SPRITE_SOFT_BPP) {
        return;
    }
    spr = Sprite_At(set, sprite);
    if (spr->bpp <= 8) {
        Sprite_DrawSoft8(dp, set, sprite);
        return;
    }
    /* True-colour raster data (SPRITE_FORMAT_RAW): Sprite_DrawSoft8's
     * true-colour path handles it, including scaling and flips. Compressed
     * formats decode through it too: Sprite_Init already converted the
     * format to RAW (see Sprite_Init's decode block). */
    if (spr->bpp == 24 || spr->bpp == 32) {
        Sprite_DrawSoft8(dp, set, sprite);
        return;
    }
    if (spr->format != SPRITE_FORMAT_SURFACE) {
        return;
    }
    target = Sprite_At(g_renderTarget, g_renderTargetSprite);
    if (target == NULL || target->format != SPRITE_FORMAT_SURFACE || target->pixels == NULL) {
        return;
    }
    if (dp->scale2_x == 1.0f && dp->scale2_y == 1.0f && dp->scale_x == 1.0f && dp->scale_y == 1.0f &&
        dp->shear_x == 0.0f && dp->shear_y == 0.0f && dp->angle == 0.0f && dp->flip == 0 && dp->flip2 == 0 &&
        dp->blend == BLEND_NONE) {
        Sprite_BlitSurface(set, sprite, (int)dp->x, (int)dp->y);
    }
}

/*
 * 0x00465B90: SDL_BlitSurface of a surface sprite onto the render target
 * surface at (x, y) (16-bit coordinates). A missing surface on either side
 * is passed as NULL, which SDL rejects.
 */
void Sprite_BlitSurface(SpriteSet *set, int sprite, int x, int y)
{
    SDL_Surface *dst_surface = NULL;
    const Sprite *target = Sprite_At(g_renderTarget, g_renderTargetSprite);
    const Sprite *spr;
    SDL_Rect dst;

    /* w and h stay uninitialised: SDL_UpperBlit only reads x and y of the destination. */
    dst.x = (Sint16)x;
    dst.y = (Sint16)y;
    if (target != NULL && target->format == SPRITE_FORMAT_SURFACE) {
        dst_surface = target->pixels;
    }
    spr = Sprite_At(set, sprite);
    if (spr != NULL && spr->format == SPRITE_FORMAT_SURFACE) {
        SDL_UpperBlit(spr->pixels, NULL, dst_surface, &dst);
    } else {
        SDL_UpperBlit(NULL, NULL, dst_surface, &dst);
    }
}

/* Draw parameters of the Sprite_Draw* helpers: every field set, no blending. */
static void Sprite_SimpleDrawParams(DrawParams *dp, float x, float y, float scale_x, float scale_y)
{
    memset(dp, 0, sizeof(DrawParams));
    dp->width_ratio = 1.0f;
    dp->width_anchor = 0.5f;
    dp->x = x;
    dp->y = y;
    dp->scale_x = scale_x;
    dp->scale_y = scale_y;
    dp->flip = 0;
    dp->scale2_x = 1.0f;
    dp->scale2_y = 1.0f;
    dp->top_stretch = 1.0f;
    dp->bottom_stretch = 1.0f;
    dp->masked = 1;
    dp->alpha_src = 1.0f;
    dp->alpha_dst = 0.0f;
    dp->blend = BLEND_NONE;
    dp->flags = 0xFFFF;
}

/* 0x00465C10: draws a sprite at (x, y) with a scale. */
void Sprite_DrawAt(SpriteSet *set, int sprite, float x, float y, float scale_x, float scale_y)
{
    DrawParams dp;

    Sprite_SimpleDrawParams(&dp, x, y, scale_x, scale_y);
    Sprite_Draw(set, sprite, &dp);
}

/* 0x00465CB0: Sprite_DrawAt with additive blending. */
void Sprite_DrawAdd(SpriteSet *set, int sprite, float x, float y, float scale_x, float scale_y)
{
    DrawParams dp;

    Sprite_SimpleDrawParams(&dp, x, y, scale_x, scale_y);
    dp.blend = BLEND_ADD;
    dp.alpha_src = 1.0f;
    dp.alpha_dst = 1.0f;
    Sprite_Draw(set, sprite, &dp);
}

/* 0x00465D60: Sprite_DrawAt with additive blending by alpha_src/alpha_dst (256 = 1.0). */
void Sprite_DrawAlpha(SpriteSet *set, int sprite, float x, float y, float scale_x, float scale_y, int alpha_src,
                      int alpha_dst)
{
    DrawParams dp;

    Sprite_SimpleDrawParams(&dp, x, y, scale_x, scale_y);
    dp.blend = BLEND_ADD;
    dp.alpha_src = (float)(alpha_src * 0.00390625);
    dp.alpha_dst = (float)(alpha_dst * 0.00390625);
    Sprite_Draw(set, sprite, &dp);
}

/* 0x00465E20: Sprite_DrawAt with subtractive blending. */
void Sprite_DrawSub(SpriteSet *set, int sprite, float x, float y, float scale_x, float scale_y)
{
    DrawParams dp;

    Sprite_SimpleDrawParams(&dp, x, y, scale_x, scale_y);
    dp.blend = BLEND_SUB;
    dp.alpha_src = 1.0f;
    dp.alpha_dst = 1.0f;
    Sprite_Draw(set, sprite, &dp);
}

/*
 * 0x00465ED0: a set holding w x h pixels of bpp bits as sprite (0, 0), with
 * pal as palette (0, 0). Paletted sprites need pal, others need 24 bits or
 * more; flags go to Sprite_Init. The set leaks when its tables cannot be
 * created.
 */
SpriteSet *SpriteSet_FromPixels(int bpp, void *pixels, int w, int h, Palette *pal, unsigned int flags)
{
    int size = ((bpp + 7) >> 3) * w * h;
    SpriteSet *set;
    Sprite spr;

    if (bpp <= 8) {
        if (pal == NULL) {
            return NULL;
        }
    } else if (bpp < 24) {
        return NULL;
    }
    set = calloc(1, sizeof(SpriteSet));
    if (set == NULL) {
        g_outOfMemory = 1;
        return NULL;
    }
    set->sprites = KeyedArray_Create(1, sizeof(Sprite));
    if (set->sprites == NULL) {
        return NULL;
    }
    set->palettes = KeyedArray_Create(1, sizeof(Palette));
    if (set->palettes == NULL) {
        return NULL;
    }
    if (pal != NULL) {
        SpriteSet_AddPalette(set, pal, 0, 0);
    }
    if (!Sprite_Init(flags, &spr, SPRITE_FORMAT_RAW, pixels, size, w, h, bpp, 0, 0)) {
        SpriteSet_Free(set);
        return NULL;
    }
    if (bpp <= 8) {
        SpriteSet_LinkPalette(set, &spr, 0, 0);
    }
    SpriteSet_AddSprite(set, &spr, 0, 0);
    return set;
}

/*
 * 0x00465FE0: estimated memory used by the set, in system memory and in
 * textures. Borrowed sprites are not counted.
 */
void SpriteSet_MemUse(SpriteSet *set, unsigned int *sys_bytes, unsigned int *tex_bytes)
{
    unsigned int sys = 0;
    unsigned int tex = 0;

    if (set != NULL) {
        if (set->palettes != NULL) {
            Palette *pal;
            for (pal = KeyedArray_First(set->palettes); pal != NULL; pal = KeyedArray_Next(set->palettes)) {
                sys += sizeof(Palette);
                if (pal->owns) {
                    if (pal->is_texture == 0) {
                        sys += pal->count * 4;
                    } else if (pal->is_texture == 1) {
                        sys += 0x1C;
                        if (pal->data != NULL) {
                            tex += GlTex_Size(pal->data);
                        }
                    }
                }
            }
        }
        if (set->shared == NULL && set->sprites != NULL) {
            Sprite *spr;
            for (spr = KeyedArray_First(set->sprites); spr != NULL; spr = KeyedArray_Next(set->sprites)) {
                sys += sizeof(Sprite);
                /* Port addition: the row table Sprite_InitRows allocated. */
                if (spr->owns_rows && spr->rows != NULL && spr->h > 0) {
                    sys += (unsigned int)spr->h * (unsigned int)sizeof(int);
                }
                if (spr->owns_pixels) {
                    sys += spr->pixels_size;
                    if (spr->format == SPRITE_FORMAT_TEXTURE && spr->pixels != NULL) {
                        tex += GlTex_Size(spr->pixels);
                    }
                }
            }
        }
        /* Port addition (SFF memory plan, P1/C3): the encoded data block is
         * part of the set's system memory, not a temporary copy. */
        if (set->shared == NULL) {
            size_t bytes = SpriteSet_GetDataSourceSize(set);

            sys += (unsigned int)(bytes > (size_t)UINT_MAX ? (size_t)UINT_MAX : bytes);
        }
        Sff3_MemUse(set, &sys, &tex);
        sys += sizeof(SpriteSet);
    }
    if (sys_bytes != NULL) {
        *sys_bytes = sys;
    }
    if (tex_bytes != NULL) {
        *tex_bytes = tex;
    }
}

/*
 * 0x00466100: a copy of w x h pixels of bpp bits keeping one pixel out of
 * each step_x x step_y block (the first pixel of the block's last row).
 */
void *Sprite_Downscale(const void *pixels, int w, int h, int step_x, int step_y, int bpp)
{
    int out_w = w / step_x;
    int bytes = (bpp + 7) >> 3;
    int out_h = h / step_y;
    const unsigned char *row;
    unsigned char *out;
    unsigned char *dst;
    int x, y, i;

    if (step_x < 1 || step_y < 1) {
        return NULL;
    }
    out = calloc(1, bytes * out_h * out_w);
    if (out == NULL) {
        g_outOfMemory = 1;
        return NULL;
    }
    dst = out;
    row = (const unsigned char *)pixels + (step_y - 1) * bytes * w;
    for (y = 0; y < out_h; y++) {
        const unsigned char *src = row;
        for (x = 0; x < out_w; x++) {
            for (i = 0; i < bytes; i++) {
                *dst++ = *src++;
            }
            src += (step_x - 1) * bytes;
        }
        row += bytes * w * step_y;
    }
    return out;
}
