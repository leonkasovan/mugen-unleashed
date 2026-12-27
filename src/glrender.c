/*
 * OpenGL renderer (original module 0x479CA0-0x47CC0F): textures (GlTex) and
 * the video memory they use, set-up and statistics, the projection, the
 * OpenGLScreen path (the RGB565 screen buffer drawn as one texture), sprite
 * drawing through GLSL programs, the clip rectangle as a scissor box, screen
 * capture, render targets ("vbufs": textures with a depth renderbuffer
 * attached to a framebuffer object), presenting, and the shaders (loaded
 * from data/<name>.vert/.frag with #defines inserted at a marker).
 *
 * GL 1.1 entry points come from opengl32; newer ones through mugen.exe's own
 * GLEW copy (the g_glew* globals), which the GL loader fills.
 *
 * Floating point follows the x87 code of the original: values the original
 * keeps on the FPU stack are doubles here, values it stores are floats.
 *
 * Quirks kept from the original:
 * - Gl_DrawQuadIndexed leaves texture unit 1 active, binds the palette
 *   texture to GL_TEXTURE_1D although streamed palettes are 2D textures, and
 *   does not disable GL_TEXTURE_2D;
 * - Gl_DrawSprite leaves GL_BLEND enabled for masked, unblended sprites that
 *   are not 32-bit; it negates the add colour of the applied PalFX in place
 *   (g_palFxApplied) to emulate inversion with blending;
 * - GlTex_Delete clamps the video memory count at 0 instead of going
 *   negative.
 */
#define WIN32_LEAN_AND_MEAN
#ifdef _WIN32
#include <windows.h>
#endif
/*
 * No <GL/gl.h> here: glad.h (from mugen.h) provides the whole GL API including
 * the fixed-function entry points this file uses, and glad.h refuses to load if
 * a GL header came first.
 */

#include "mugen.h"
#ifdef MUGEN_PS5
#include "load_profile.h"
#endif
#include "sprite_shader.h"
#ifdef MUGEN_VITA_GL
#include "vita_diagnostics.h"
#include "vita_vertex_interface.h"
#endif
#include <stdlib.h>
#include "shader_src.h"
#include "gl_size.h"
#include "gl_mvp.h"
#include "batchprof.h"
#include "sffatlas.h"

/*
 * Port addition: the sprite shaders are embedded (src/shaders/). The game's own
 * data/{indexed,rgba}.{vert,frag} are still loaded first when present -- they are
 * Elecbyte content and fidelity validation compares against them -- so these
 * literals are the fallback for an installation that lacks them. The Vita build
 * reads its rewritten vitaGL dialect instead of the desktop one.
 */
#if defined(MUGEN_VITA_GL)
#include "vita/indexed.vert.h"
#include "vita/indexed.frag.h"
#include "vita/rgba.vert.h"
#include "vita/rgba.frag.h"
#else
#include "desktop/indexed.vert.h"
#include "desktop/indexed.frag.h"
#include "desktop/rgba.vert.h"
#include "desktop/rgba.frag.h"
#endif

#ifndef MUGEN_VITA_GL
static GlProgram atlas_indexed, atlas_rgba;
#endif

/* The embedded source for a sprite shader family+extension, or NULL. */
static const char *Glr_EmbeddedShader(const char *name, const char *ext)
{
    int vert = strcmp(ext, ".vert") == 0;
    int indexed = strcmp(name, "indexed") == 0;

    if (indexed) {
#if defined(MUGEN_VITA_GL)
        return vert ? g_shader_vita_indexed_vert : g_shader_vita_indexed_frag;
#else
        return vert ? g_shader_desktop_indexed_vert : g_shader_desktop_indexed_frag;
#endif
    }
#if defined(MUGEN_VITA_GL)
    return vert ? g_shader_vita_rgba_vert : g_shader_vita_rgba_frag;
#else
    return vert ? g_shader_desktop_rgba_vert : g_shader_desktop_rgba_frag;
#endif
}

static void Glr_ForgetFormat(const GlTex *tex);
static int *Glr_FormatSlot(const GlTex *tex);
static void Glr_FreeProgram(GlProgram *prog);
static int Glr_LogObject(unsigned int obj, int is_shader);
static int Glr_LoadShader(const char **defines, GlProgram *prog, const char *name, int atlas,
                          const SpriteShaderAsset *asset);
typedef struct GlrEffectProgram {
    unsigned id;
    unsigned variant;
    int indexed;            /* the sprite family the program was built for */
    GlProgram program;
    int params[16], time, elapsed, resolution, aspect, textures[2], grab, alpha;
} GlrEffectProgram;
static GlrEffectProgram effect_programs[32];
static unsigned effect_cursor;

/*
 * The effect program for the draw in flight (indexed/rgba x special quad), or
 * NULL to draw with the stock program. Programs are compiled on first use and
 * cached by asset, variant and sprite family in a bounded FIFO.
 *
 * Port integration: Glr_LoadShader takes the asset, so the effect body is
 * spliced into whichever texture source this build prefers (the game's data/
 * file on desktop, the embedded dialect on Vita).
 *
 * Port fix: indexed and RGBA sprites need separate cache entries because
 * only indexed sprites sample a palette. A zero program with a populated key
 * caches a failure until eviction or renderer reset, avoiding per-draw retries.
 */
#define GLR_EFFECT_PROGRAM_SLOTS 32

static const GlrEffectProgram *Glr_SelectEffect(int variant, int indexed, const SpriteShaderAsset *asset)
{
    GlrEffectProgram *entry;
    unsigned id, program;
    int i;

    if (!g_spriteShaderDraw || asset == NULL || variant < 0 || variant >= GL_PROGRAM_COUNT) {
        return NULL;
    }
    id = SpriteShader_ProgramId(asset);
    for (i = 0; i < GLR_EFFECT_PROGRAM_SLOTS; ++i) {
        entry = &effect_programs[i];
        if (entry->id == id && entry->variant == (unsigned)variant && entry->indexed == indexed) {
            return entry->program.program != 0 ? entry : NULL;
        }
    }

    entry = &effect_programs[effect_cursor++ % GLR_EFFECT_PROGRAM_SLOTS];
    Glr_FreeProgram(&entry->program);
    entry->id = id;
    entry->variant = (unsigned)variant;
    entry->indexed = indexed;
    /*
     * The effect wraps the stock colour function, so it takes the stock
     * variant's own define set: the same index mode, perspective mode and
     * PalFX disables the program it replaces would have used.
     */
    if (!Glr_LoadShader(g_glShaderDefines[variant], &entry->program, indexed ? "indexed" : "rgba", 0, asset)) {
        Log_Printf("ShaderSet: GL effect failed for %s, using stock shader\n", SpriteShader_AssetPath(asset));
        /* The key stays: this is a known failure, not an empty slot. */
        return NULL;
    }
    program = entry->program.program;
#ifdef MUGEN_VITA_GL
    for (i = 0; i < 4; ++i) {
        char name[24];
        snprintf(name, sizeof(name), "mugenParams%d", i);
        entry->params[i] = g_glewGetUniformLocation(program, name);
    }
#else
    for (i = 0; i < 16; ++i) {
        char name[24];
        snprintf(name, sizeof(name), "param[%d]", i);
        entry->params[i] = g_glewGetUniformLocation(program, name);
    }
#endif
    entry->textures[0] = g_glewGetUniformLocation(program, "tex1");
    entry->textures[1] = g_glewGetUniformLocation(program, "tex2");
    entry->grab = g_glewGetUniformLocation(program, "bgl_RenderedTexture");
#ifdef MUGEN_VITA_GL
    if (entry->grab != -1) {
        Glr_FreeProgram(&entry->program);
        Log_Printf("ShaderSet: framebuffer sampling is disabled on VitaGL\n");
        return NULL;
    }
#endif
    entry->time = g_glewGetUniformLocation(program, "iTime");
    entry->elapsed = g_glewGetUniformLocation(program, "sTime");
    entry->resolution = g_glewGetUniformLocation(program, "iResolution");
    entry->aspect = g_glewGetUniformLocation(program, "aspectRatio");
    entry->alpha = g_glewGetUniformLocation(program, "mugenAlphaMul");
    Log_Printf("ShaderSet: GL effect ready for %s\n", SpriteShader_AssetPath(asset));
    return entry;
}

static void Glr_EffectUniforms(const GlrEffectProgram *effect, const DrawParams *dp)
{
    const SpriteShaderState *state = g_spriteShaderDraw;
    int i;

#ifdef MUGEN_VITA_GL
    for (i = 0; i < 4; ++i) {
        if (effect->params[i] != -1) {
            glUniform4fv(effect->params[i], 1, state->params + i * 4);
        }
    }
#else
    for (i = 0; i < 16; ++i) {
        if (effect->params[i] >= 0) {
            g_glewUniform1f(effect->params[i], state->params[i]);
        }
    }
#endif
    SpriteShader_BindResources(effect->textures, effect->grab);
    if (effect->time >= 0) {
        g_glewUniform1f(effect->time, (float)g_game->frames / 60.0f);
    }
    if (effect->elapsed >= 0) {
        g_glewUniform1f(effect->elapsed, (float)state->elapsed);
    }
    if (effect->resolution >= 0) {
        g_glewUniform2f(effect->resolution, (float)g_targetWidth, (float)g_targetHeight);
    }
    if (effect->aspect >= 0) {
        g_glewUniform1f(effect->aspect, SpriteShader_Aspect());
    }
    /*
     * Port fix: a full-screen element's effect writes its own colour, so it
     * never reaches the stock body's "color *= src_alphamul" and "alpha = 64,64"
     * would contribute at full strength. SpriteShader_Fragment scales the
     * effect's output by this instead; a sprite draw leaves it at 1 because its
     * effect already gets the alpha through ikemenSpriteColor().
     */
    if (effect->alpha >= 0) {
        g_glewUniform1f(effect->alpha, SpriteShader_FullScreen() ? dp->alpha_src : 1.0f);
    }
}

/* Streaming sprite texture cache (defined with Gl_DrawSprite below). */
static size_t Glr_StreamBudget(void);
static void Glr_StreamDropAll(int delete_gl);
static void Glr_StreamLog(void);
static unsigned int g_attachedTexture, g_attachedDepth;

/* Port fix: reject unsafe payloads and impossible storage before touching GL. */
static int Glr_TextureSize(int w, int h)
{
    return GlImage_Size(w, h, 4, NULL, NULL) &&
           (g_glMaxTextureSize <= 0 || (w <= g_glMaxTextureSize && h <= g_glMaxTextureSize));
}

#ifdef MUGEN_VITA_GL
/* port/psvita/src/vita_gl_shim.h is included by mugen.h; nothing extra here. */
#endif

/* GL constants newer than GL 1.1. */
#define GLR_CLAMP_TO_EDGE               0x812F
#define GLR_TEXTURE0                    0x84C0
#define GLR_TEXTURE1                    0x84C1
#define GLR_CONSTANT_COLOR              0x8001
#define GLR_CONSTANT_ALPHA              0x8003
#define GLR_FUNC_ADD                    0x8006
#define GLR_FUNC_REVERSE_SUBTRACT       0x800B
#define GLR_SHADING_LANGUAGE_VERSION    0x8B8C
#define GLR_FRAGMENT_SHADER             0x8B30
#define GLR_VERTEX_SHADER               0x8B31
#define GLR_INFO_LOG_LENGTH             0x8B84
#define GLR_FRAMEBUFFER                 0x8D40
#define GLR_RENDERBUFFER                0x8D41
#define GLR_COLOR_ATTACHMENT0           0x8CE0
#define GLR_DEPTH_ATTACHMENT            0x8D00
#define GLR_FRAMEBUFFER_COMPLETE        0x8CD5

/* Size of the #define text of a program. */
#define GLR_DEFINES_SIZE 0x1FA0

#ifdef MUGEN_VITA_GL
#ifndef MUGEN_VITA_RENDER_CACHE
#define MUGEN_VITA_RENDER_CACHE 1
#endif
/* Port optimization: bounded sidecars preserve GlProgram/GlTex's original
 * layout. Eviction only loses an optimization; the next use rebuilds state.
 * Two full shader sets can coexist during transactional replacement. */
typedef struct GlrVitaUniforms {
    float add[3], mul[3], colorbal, texsize[2], alpha;
    int mask, invert;
} GlrVitaUniforms;
typedef struct GlrVitaProgram {
    unsigned int id;
    VitaGlVertexInterface vertex;
    int samplers_valid, uniforms_valid;
    GlrVitaUniforms uniforms;
} GlrVitaProgram;
typedef struct GlrVitaSampler {
    const GlTex *owner;
    unsigned int id, valid;
    int value[4];
} GlrVitaSampler;
static GlrVitaProgram g_vitaPrograms[4 * GL_PROGRAM_COUNT];
static GlrVitaSampler g_vitaSamplers[64];
static unsigned int g_vitaProgramNext, g_vitaSamplerNext;
static GlrVitaProgram *g_vitaLastProgram;
static GlrVitaSampler *g_vitaLastSampler;
static unsigned long long g_vitaUniformSkips, g_vitaParameterSkips;

static GlrVitaProgram *Glr_VitaProgram(unsigned int id)
{
    size_t i;
    GlrVitaProgram *slot = NULL;
    if (id == 0) return NULL;
    if (MUGEN_VITA_RENDER_CACHE) {
        if (g_vitaLastProgram != NULL && g_vitaLastProgram->id == id) return g_vitaLastProgram;
        for (i = 0; i < sizeof(g_vitaPrograms) / sizeof(g_vitaPrograms[0]); i++) {
            if (g_vitaPrograms[i].id == id) return g_vitaLastProgram = &g_vitaPrograms[i];
            if (g_vitaPrograms[i].id == 0 && slot == NULL) slot = &g_vitaPrograms[i];
        }
    }
    if (slot == NULL) slot = &g_vitaPrograms[g_vitaProgramNext++ % (4 * GL_PROGRAM_COUNT)];
    memset(slot, 0, sizeof(*slot));
    slot->id = id;
    slot->vertex.position = glGetAttribLocation(id, "aPosition");
    slot->vertex.texcoord = glGetAttribLocation(id, "aTexCoord");
    slot->vertex.matrix = glGetUniformLocation(id, "uMvp");
    return g_vitaLastProgram = slot;
}

static void Glr_VitaForgetProgram(unsigned int id)
{
    size_t i;
    if (id == 0) return;
    for (i = 0; i < sizeof(g_vitaPrograms) / sizeof(g_vitaPrograms[0]); i++) {
        if (g_vitaPrograms[i].id == id) memset(&g_vitaPrograms[i], 0, sizeof(g_vitaPrograms[i]));
    }
    g_vitaLastProgram = NULL;
}

static void Glr_VitaForgetSampler(const GlTex *tex)
{
    size_t i;
    g_vitaLastSampler = NULL;
    for (i = 0; i < sizeof(g_vitaSamplers) / sizeof(g_vitaSamplers[0]); i++) {
        if (g_vitaSamplers[i].owner == tex) memset(&g_vitaSamplers[i], 0, sizeof(g_vitaSamplers[i]));
    }
}
#endif

/* Port optimization: callers bind tex's GL_TEXTURE_2D first. All engine
 * mutations of those sampling parameters pass here, including calibration.
 * Raw GL calls on unrelated probe textures cannot poison this cache. */
void GlTex_SetParameter(const GlTex *tex, int name, int value)
{
#if defined(MUGEN_VITA_GL) && MUGEN_VITA_RENDER_CACHE
    size_t i;
    GlrVitaSampler *slot = NULL;
    unsigned int bit;
    int field;
    switch (name) {
    case GL_TEXTURE_WRAP_S: field = 0; break;
    case GL_TEXTURE_WRAP_T: field = 1; break;
    case GL_TEXTURE_MIN_FILTER: field = 2; break;
    case GL_TEXTURE_MAG_FILTER: field = 3; break;
    default: glTexParameteri(GL_TEXTURE_2D, name, value); return;
    }
    if (tex == NULL || tex->id == 0) { glTexParameteri(GL_TEXTURE_2D, name, value); return; }
    /* Other legal values and invalid input keep the driver's own semantics;
     * do not remember a parameter call which the driver might reject. */
    if ((field < 2 && value != GL_CLAMP && value != GLR_CLAMP_TO_EDGE && value != GL_REPEAT) ||
        (field >= 2 && value != GL_NEAREST && value != GL_LINEAR)) {
        Glr_VitaForgetSampler(tex);
        glTexParameteri(GL_TEXTURE_2D, name, value); return;
    }
    if (g_vitaLastSampler != NULL && g_vitaLastSampler->owner == tex && g_vitaLastSampler->id == tex->id) {
        slot = g_vitaLastSampler;
    } else {
        for (i = 0; i < sizeof(g_vitaSamplers) / sizeof(g_vitaSamplers[0]); i++) {
            if (g_vitaSamplers[i].owner == tex && g_vitaSamplers[i].id == tex->id) {
                slot = &g_vitaSamplers[i]; break;
            }
        }
    }
    if (slot == NULL) {
        slot = &g_vitaSamplers[g_vitaSamplerNext++ % 64];
        memset(slot, 0, sizeof(*slot)); slot->owner = tex; slot->id = tex->id;
    }
    g_vitaLastSampler = slot;
    bit = 1u << field;
    if ((slot->valid & bit) && slot->value[field] == value) { g_vitaParameterSkips++; return; }
    glTexParameteri(GL_TEXTURE_2D, name, value);
    slot->value[field] = value; slot->valid |= bit;
#else
    (void)tex;
    glTexParameteri(GL_TEXTURE_2D, name, value);
#endif
}

/* Drains the GL error queue. */
static void Glr_ClearErrors(void)
{
    while (glGetError() != GL_NO_ERROR) {
    }
}

/* Drains the GL error queue, returning the last error (GL_NO_ERROR for none). */
static GLenum Glr_LastError(void)
{
    GLenum err = GL_NO_ERROR;
    GLenum e;

    while ((e = glGetError()) != GL_NO_ERROR) {
        err = e;
    }
    return err;
}

/* Counts an allocation of bytes of video memory and the peak. */
static void Glr_AddMemory(GlTex *tex, unsigned int bytes)
{
    tex->size = bytes;
    g_glTexMemory += bytes;
    if (g_glTexMemory > g_glTexMemoryPeak) {
        g_glTexMemoryPeak = g_glTexMemory;
    }
}

static Sprite *Glr_SpriteAt(const SpriteSet *set, int index)
{
    return KeyedArray_At(set->sprites, index);
}

/* ---- textures ---- */

/* 0x00479CA0: a new texture object with a GL texture name; NULL on failure. */
GlTex *GlTex_Create(void)
{
    GlTex *tex = calloc(1, sizeof(GlTex));

    if (tex == NULL) {
        g_outOfMemory = 1;
        return NULL;
    }
    if (!GlTex_Init(tex)) {
        if (GlTex_Delete(tex)) {
            free(tex);
        }
        return NULL;
    }
    return tex;
}

/* 0x00479CF0: deletes and frees a texture; 0 (nothing freed) while it is referenced. */
int GlTex_Free(GlTex *tex)
{
    if (tex != NULL) {
        if (!GlTex_Delete(tex)) {
            return 0;
        }
        free(tex);
    }
    return 1;
}

/* 0x00479D20: clears tex and generates its texture name; 0 on a GL error. */
int GlTex_Init(GlTex *tex)
{
    if (tex == NULL) return 0;
    Glr_ForgetFormat(tex);
#ifdef MUGEN_VITA_GL
    Glr_VitaForgetSampler(tex);
#endif
    Glr_ClearErrors();
    tex->id = 0;
    tex->w = 0;
    tex->h = 0;
    tex->gles_internal_format = 0;
    tex->depth = 0;
    tex->refs = 0;
    tex->size = 0;
    glGenTextures(1, &tex->id);
    return Glr_LastError() == GL_NO_ERROR && tex->id != 0;
}

/*
 * 0x00479D70: deletes the GL objects of tex (not the structure); 0 while it
 * is referenced.
 */
int GlTex_Delete(GlTex *tex)
{
    GlBatch_Flush();
    if (tex == NULL) return 0;
    if (tex->refs > 0) {
        return 0;
    }
    if (tex->depth != 0) {
        g_glewDeleteRenderbuffersEXT(1, &tex->depth);
    }
    tex->depth = 0;
#ifdef MUGEN_VITA_GL
    Glr_VitaForgetSampler(tex);
#endif
    if (tex->id != 0) {
        if (g_attachedTexture == tex->id) {
            g_attachedTexture = g_attachedDepth = 0;
        }
        glDeleteTextures(1, &tex->id);
        if (g_glTexMemory < tex->size) {
            g_glTexMemory = 0;
        } else {
            g_glTexMemory -= tex->size;
        }
    }
    tex->id = 0;
    tex->w = tex->h = 0;
    tex->size = 0;
    Glr_ForgetFormat(tex);
    return 1;
}

/* 0x00479E00: allocates w x h RGBA texels for tex (no data). */
int GlTex_Alloc(GlTex *tex, int w, int h)
{
    GlBatch_Flush();
    GLenum err;

    if (tex == NULL || tex->id == 0 || !Glr_TextureSize(w, h)) return 0;
    Glr_ClearErrors();
    glBindTexture(GL_TEXTURE_2D, tex->id);
#ifdef MUGEN_PS5
    uint64_t allocation_started = MugenPs5_LoadTick();
#endif
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
#ifdef MUGEN_PS5
    MugenPs5_LoadRecord(PS5_LOAD_ALLOCATE, allocation_started);
#endif
    err = Glr_LastError();
    if (err == GL_NO_ERROR) {
        Glr_AddMemory(tex, Gl_TexBytes((unsigned int)(w * h), GL_RGBA));
        *Glr_FormatSlot(tex) = GL_RGBA;
        tex->h = h;
        tex->w = w;
    } else {
        Glr_ForgetFormat(tex); /* Failed allocation cannot qualify a SubImage retry. */
    }
    return err == GL_NO_ERROR;
}

/*
 * 0x00479EC0: uploads w x h pixels of bpp bits (8: luminance, 24: RGB, 32:
 * premultiplied RGBA) to tex. Other depths return 0.
 */
int GlTex_Upload2D(int h, int bpp, GlTex *tex, const void *pixels, int w)
{
    if (tex == NULL || tex->id == 0 || !Glr_TextureSize(w, h)) return 0;
    if (bpp <= 8) {
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        return GlTex_Upload(tex, h, GL_LUMINANCE, w, GL_LUMINANCE, pixels);
    }
    if (bpp == 24) {
        glPixelStorei(GL_PACK_ALIGNMENT, 4);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        return GlTex_Upload(tex, h, GL_RGB, w, GL_RGB, pixels);
    }
    if (bpp == 32) {
        return GlTex_UploadRGBA(h, w, tex, pixels);
    }
    return 0;
}

/*
 * Scratch buffer for premultiplied uploads (see PLANS.md,
 * rendering optimization step 3): the streaming path converts one sprite at a
 * time, so a single buffer that grows as needed replaces a malloc and a free
 * of up to 4 MB per sprite draw. Freed at exit by Glr_FreePremultiply.
 */
static unsigned char *g_premulScratch;
static int g_premulScratchSize;

static void Glr_FreePremultiply(void)
{
    free(g_premulScratch);
    g_premulScratch = NULL;
    g_premulScratchSize = 0;
}

/* 0x0047A640: premultiply RGBA pixels into reused scratch storage. */
static unsigned char *Gl_PremultiplyScratch(int bytes, const unsigned char *src)
{
    unsigned char *dst;
    int n;

    if (bytes > g_premulScratchSize) {
        unsigned char *bigger = realloc(g_premulScratch, (size_t)bytes);
        if (bigger == NULL) {
            return NULL;
        }
        g_premulScratch = bigger;
        g_premulScratchSize = bytes;
    }
    dst = g_premulScratch;
    for (n = bytes / 4; n > 0; n--) {
        unsigned int a = src[3];
        dst[0] = (unsigned char)(src[0] * a / 255);
        dst[1] = (unsigned char)(src[1] * a / 255);
        dst[2] = (unsigned char)(src[2] * a / 255);
        dst[3] = (unsigned char)a;
        src += 4;
        dst += 4;
    }
    return g_premulScratch;
}

/*
 * 0x00479F60: uploads w x h RGBA pixels to tex, premultiplied by their alpha (NULL: no data).
 *
 * The original took a malloc'ed premultiplied copy; the scratch buffer keeps the
 * same pixels without the per-draw allocation.
 */
int GlTex_UploadRGBA(int h, int w, GlTex *tex, const void *pixels)
{
    const unsigned char *upload = pixels;
    int ok;
    size_t bytes;

    if (tex == NULL || !Glr_TextureSize(w, h) || !GlImage_Size(w, h, 4, NULL, &bytes)) return 0;
    if (pixels != NULL) {
        upload = Gl_PremultiplyScratch((int)bytes, pixels);
        if (upload == NULL) {
            return 0;
        }
    }
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    ok = GlTex_Upload(tex, h, GL_RGBA, w, GL_RGBA, upload);
    return ok;
}

/*
 * The internal format last uploaded to each texture, so GlTex_Upload can tell
 * whether a reallocation can be replaced by a plain write. There is one system
 * texture per role and they are re-created by GlTex_Create, so remembering the
 * formats of the ones in use is enough; a fresh texture reports 0.
 */
#define GLR_FORMAT_SLOTS 4
static const GlTex *g_texFormatTex[GLR_FORMAT_SLOTS];
static int g_texFormat[GLR_FORMAT_SLOTS];

static void Glr_ForgetFormat(const GlTex *tex)
{
    int i;
    for (i = 0; i < GLR_FORMAT_SLOTS; i++) {
        if (g_texFormatTex[i] == tex) {
            g_texFormatTex[i] = NULL;
            g_texFormat[i] = 0;
        }
    }
}

static int *Glr_FormatSlot(const GlTex *tex)
{
    int i;

    for (i = 0; i < GLR_FORMAT_SLOTS; i++) {
        if (g_texFormatTex[i] == tex) {
            return &g_texFormat[i];
        }
    }
    for (i = 0; i < GLR_FORMAT_SLOTS; i++) {
        if (g_texFormatTex[i] == NULL) {
            g_texFormatTex[i] = tex;
            g_texFormat[i] = 0;
            return &g_texFormat[i];
        }
    }
    /* Table full: forget slot 0 and take it. A forgotten format only costs a
     * reallocation on that texture's next upload. */
    g_texFormatTex[0] = tex;
    g_texFormat[0] = 0;
    return &g_texFormat[0];
}

/*
 * 0x00479FE0: binds tex and uploads w x h pixels (nearest filtering, clamped).
 *
 * When tex already holds w x h texels of the same internal format (the usual
 * case for the streamed sprite and palette textures) the pixels are written
 * with glTexSubImage2D instead of reallocating the texture with glTexImage2D.
 * tex->w/h and the video memory accounting are kept exactly as the original
 * had them (Glr_AddMemory is still called, over-counting and all: it is what
 * mugen.log's "Max used tex mem" reports), so only the redundant reallocation
 * is skipped (PLANS.md, rendering optimization step 3).
 */
int GlTex_Upload(GlTex *tex, int h, int internal_format, int w, int format, const void *pixels)
{
    GlBatch_Flush();
    int *stored;
    int reuse;
    GLenum err;

    if (tex == NULL || tex->id == 0 || !Glr_TextureSize(w, h)) return 0;
    stored = Glr_FormatSlot(tex);
    /* NULL specifies allocation without client data, never a sub-image read. */
    reuse = pixels != NULL && tex->w == w && tex->h == h && *stored == internal_format;
    Glr_ClearErrors();
    glBindTexture(GL_TEXTURE_2D, tex->id);
    GlTex_SetParameter(tex, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    GlTex_SetParameter(tex, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    GlTex_SetParameter(tex, GL_TEXTURE_WRAP_S, GL_CLAMP);
    GlTex_SetParameter(tex, GL_TEXTURE_WRAP_T, GL_CLAMP);
#ifdef MUGEN_PS5
    uint64_t upload_started = MugenPs5_LoadTick();
#endif
    if (reuse) {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, format, GL_UNSIGNED_BYTE, pixels);
    } else {
        glTexImage2D(GL_TEXTURE_2D, 0, internal_format, w, h, 0, format, GL_UNSIGNED_BYTE, pixels);
    }
#ifdef MUGEN_PS5
    MugenPs5_LoadRecord(pixels != NULL ? PS5_LOAD_UPLOAD : PS5_LOAD_ALLOCATE, upload_started);
#endif
    err = Glr_LastError();
    if (err == GL_NO_ERROR) {
        *stored = internal_format;
        Glr_AddMemory(tex, Gl_TexBytes((unsigned int)(w * h), internal_format));
        tex->w = w;
        tex->h = h;
    } else {
        /* A failed allocation cannot qualify the next upload for reuse. */
        *stored = 0;
    }
    return err == GL_NO_ERROR;
}

/* 0x0047A0E0: uploads width RGBA pixels to tex as a 1D texture (palettes). */
int GlTex_Upload1D(GlTex *tex, int width, const void *pixels)
{
    GlBatch_Flush();
    GLenum err;

    if (tex == NULL || tex->id == 0 || !Glr_TextureSize(width, 1)) return 0;
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    Glr_ClearErrors();
#ifdef MUGEN_VITA_GL
    /* Port fix: stored and streamed palettes both match the Vita 2D sampler. */
    glBindTexture(GL_TEXTURE_2D, tex->id);
    GlTex_SetParameter(tex, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    GlTex_SetParameter(tex, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    GlTex_SetParameter(tex, GL_TEXTURE_WRAP_S, GLR_CLAMP_TO_EDGE);
    GlTex_SetParameter(tex, GL_TEXTURE_WRAP_T, GLR_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
#else
    glBindTexture(GL_TEXTURE_1D, tex->id);
    glTexParameteri(GL_TEXTURE_1D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_1D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_1D, GL_TEXTURE_WRAP_S, GLR_CLAMP_TO_EDGE);
#ifdef MUGEN_PS5
    uint64_t upload_started = MugenPs5_LoadTick();
#endif
    glTexImage1D(GL_TEXTURE_1D, 0, GL_RGBA, width, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
#ifdef MUGEN_PS5
    MugenPs5_LoadRecord(pixels != NULL ? PS5_LOAD_UPLOAD : PS5_LOAD_ALLOCATE, upload_started);
#endif
#endif
    err = Glr_LastError();
    if (err == GL_NO_ERROR) {
        Glr_AddMemory(tex, Gl_TexBytes((unsigned int)width, GL_RGBA));
        tex->w = width;
        tex->h = 0;
    }
    return err == GL_NO_ERROR;
}

/* 0x0047A1F0: gives a texture a depth renderbuffer of its size (render targets). */
int GlTex_AllocDepth(GlTex *tex)
{
    unsigned int depth = 0;
    GLenum err;
    if (tex == NULL || tex->id == 0 || !Glr_TextureSize(tex->w, tex->h)) return 0;
    if (tex->depth != 0) return 1;
    Glr_ClearErrors();
    g_glewGenRenderbuffersEXT(1, &depth);
    if (depth != 0) {
        g_glewBindRenderbufferEXT(GLR_RENDERBUFFER, depth);
        g_glewRenderbufferStorageEXT(GLR_RENDERBUFFER, GL_DEPTH_COMPONENT, tex->w, tex->h);
        g_glewBindRenderbufferEXT(GLR_RENDERBUFFER, 0);
    }
    err = Glr_LastError();
    if (depth == 0 || err != GL_NO_ERROR) {
        if (depth != 0) g_glewDeleteRenderbuffersEXT(1, &depth);
        return 0;
    }
    tex->depth = depth;
    return 1;
}

/* ---- OpenGLScreen ---- */

/* 0x0047A260: uploads the w x h RGBA screen to the top left of g_glScreenTexCur. */
int GlScreen_Upload(int h, int w, const void *pixels)
{
    GlBatch_Flush();
    GlTex *tex = g_glScreenTexCur;
    GLenum err;

    Glr_ClearErrors();
    glBindTexture(GL_TEXTURE_2D, tex->id);
    GlTex_SetParameter(tex, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    GlTex_SetParameter(tex, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    GlTex_SetParameter(tex, GL_TEXTURE_WRAP_S, GL_CLAMP);
    GlTex_SetParameter(tex, GL_TEXTURE_WRAP_T, GL_CLAMP);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    err = Glr_LastError();
    g_glScreenUploadW = w;
    g_glScreenUploadH = h;
    return err == GL_NO_ERROR;
}

/* 0x0047A320: draws the uploaded screen over w x h pixels of the window. */
void GlScreen_Draw(int w, int h)
{
    GlBatch_Flush();
    GlTex *tex = g_glScreenTexCur;
    float u = (float)((double)g_glScreenUploadW / tex->w);
    float v = (float)((double)g_glScreenUploadH / tex->h);
    float fw, fh;

    glEnable(GL_TEXTURE_2D);
    glTexEnvf(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, (float)GL_REPLACE);
    glBindTexture(GL_TEXTURE_2D, tex->id);
    glBegin(GL_TRIANGLE_STRIP);
    glTexCoord2f(0.0f, 0.0f);
    glVertex3f(0.0f, 0.0f, 0.0f);
    glTexCoord2f(u, 0.0f);
    fw = (float)w;
    glVertex3f(fw, 0.0f, 0.0f);
    glTexCoord2f(0.0f, v);
    fh = (float)h;
    glVertex3f(0.0f, fh, 0.0f);
    glTexCoord2f(u, v);
    glVertex3f(fw, fh, 0.0f);
    glEnd();
    glFlush();
    glDisable(GL_TEXTURE_2D);
}

/*
 * 0x0047A460: video memory of pixels texels of a GL internal format, as the
 * original estimates it (its own table, with unsigned wrapping).
 */
unsigned int Gl_TexBytes(unsigned int pixels, int format)
{
    if (format > 0x803C) {
        if (format == 0x81A5) {
            return pixels * 2;
        }
        if (format < 0x81A5) {
            /* 0x803D..0x805B */
            static const unsigned char sizes[] = {
                2, 2, 1, 1, 2, 2, 2, 2, 2, 4, 4, 4, 1, 1, 1, 2, 2, 1, 2, 2, 4, 4, 8, 8, 1, 2, 4, 4, 4, 8, 8,
            };
            unsigned int i = (unsigned int)(format - 0x803D);
            return i < sizeof(sizes) ? pixels * sizes[i] : pixels;
        }
        if (format > 0x8815) {
            if (format == 0x8C40 || format == 0x8C41) {
                return pixels * 4;
            }
            if (format > 0x8C41) {
                /* 0x8C42..0x8C47 */
                static const unsigned char sizes[] = { 8, 8, 2, 2, 1, 1 };
                unsigned int i = (unsigned int)(format - 0x8C42);
                return i < sizeof(sizes) ? pixels * sizes[i] : pixels;
            } else {
                /* 0x8816..0x881E */
                static const unsigned char sizes[] = { 4, 4, 4, 1, 8, 8, 4, 2, 2 };
                unsigned int i = (unsigned int)(format - 0x8816);
                return i < sizeof(sizes) ? pixels * sizes[i] : pixels;
            }
        }
        if (format >= 0x8814) {
            return pixels << 4;
        }
        if (format > 0x84EA) {
            switch (format) {
            case 0x84EC:
                return pixels >> 1;
            case 0x84ED:
                return (pixels * 4) >> 3;
            case 0x84EE:
                return (pixels * 4) >> 2;
            default:
                return pixels;
            }
        }
        if (format >= 0x84E9) {
            return pixels >> 1;
        }
        if (format > 0x83F1) {
            return format <= 0x83F3 ? (pixels * 4) >> 2 : pixels;
        }
        if (format >= 0x83F0) {
            return (pixels * 4) >> 3;
        }
        if (format >= 0x81A6 && format <= 0x81A7) {
            return pixels * 4;
        }
        return pixels;
    }
    if (format >= 0x803B) {
        return pixels;
    }
    if (format > 0x1906) {
        if (format > 0x190A) {
            return pixels;
        }
        if (format == 0x190A) {
            return pixels * 2;
        }
        return format <= 0x1908 ? pixels * 4 : pixels;
    }
    if (format == 0x1906 || format > 4) {
        return pixels;
    }
    if (format >= 3) {
        return pixels * 4;
    }
    if (format == 2) {
        return pixels * 2;
    }
    return pixels;
}

/* ---- set-up ---- */

/*
 * 0x0047A6D0: starts the renderer once (GL loader, driver strings in the
 * match log, the system textures). framebuffers: the OpenGL renderer, which
 * needs GL 2.0, NPOT textures, framebuffer objects and fragment programs,
 * detects the sprite offsets and loads the shaders. Returns 0 on failure.
 */
int Gl_Init(int framebuffers)
{
    int h = g_videoHeight;
    int w = g_videoWidth;
    const GLubyte *s;

    if (g_glInitialized) {
        return 1;
    }
    /*
     * Loads the GL entry points and fills the capability flags. The original
     * called glewInit() here; glad's loader does the same job. A NULL return
     * means no usable context, which the glGetString checks below would report
     * anyway, so the value is not treated as fatal -- same as the original,
     * which ignored glewInit's status.
     */
#ifdef MUGEN_VITA_GL
    /*
     * PS Vita port (port/psvita): there is no loader to run. vitaGL links its
     * GL 2.1 entry points directly and fills the same capability flags from
     * glGetString, which is all gladLoadGL() did for this code.
     */
    /*
     * Fix (port change): the probe's result used to be ignored, and it
     * publishes the capability flags before it finishes checking them -- so a
     * context the probe had just rejected (no FBO, no NPOT) still passed
     * Gl_Init's flag tests. The caller of this function expects 0 to mean "this
     * renderer cannot run here", which is exactly what the probe reports.
     */
    if (!VitaGl_Probe()) {
        MatchLog_Printf(3, "GL: Vita capability probe failed; renderer unavailable.\n");
        return 0;
    }
#elif defined(MUGEN_PS5)
    uint64_t loader_started = MugenPs5_LoadTick();
    int loaded = gladLoadGLLoader((GLADloadproc)SDL_GL_GetProcAddress);
    MugenPs5_LoadRecord(PS5_LOAD_LOADER, loader_started);
    if (!loaded) {
        Log_Printf("GL: PS5 Compatibility context loader failed.\n");
        return 0;
    }
#else
    gladLoadGL();
#endif
    if ((s = glGetString(GL_VERSION)) != NULL) {
        MatchLog_Printf(7, "Version: %s\n", s);
    }
    if ((s = glGetString(GL_RENDERER)) != NULL) {
        MatchLog_Printf(7, "Renderer: %s\n", s);
    }
    if ((s = glGetString(GL_VENDOR)) != NULL) {
        MatchLog_Printf(7, "Vendor: %s\n", s);
    }
    if ((s = glGetString(GLR_SHADING_LANGUAGE_VERSION)) != NULL) {
        MatchLog_Printf(7, "GLSL version: %s\n", s);
    }
    if ((s = glGetString(GL_EXTENSIONS)) != NULL) {
        MatchLog_Printf(7, "Extensions: %s\n", s);
    }
    if (framebuffers == 1) {
        if (!g_glewVersion20) {
            MatchLog_Printf(3, "GL: OpenGL version is below 2.0 (2.0 or higher required).\n");
            return 0;
        }
        if (!g_glewArbTextureNpot) {
            MatchLog_Printf(3, "GL: Video driver does not support ARB_texture_non_power_of_two.\n");
            return 0;
        }
        if (!g_glewExtFramebufferObject) {
            MatchLog_Printf(3, "GL: Video driver does not support EXT_framebuffer_object.\n");
            return 0;
        }
#ifndef MUGEN_VITA_GL
        /*
         * ARB_fragment_program is required only on the desktop path, where it
         * stood in for "this driver can use the shaders at all". The engine
         * never actually uses the extension: the .frag files in data/ are plain GLSL, and
         * the Vita's VitaGL is an OpenGL ES 2.0 implementation that does not
         * advertise ARB_fragment_program. Requiring it there rejected every
         * context that could in fact run the renderer.
         *
         * Fix (port change, RENDERING_PLAN.md V2): on the Vita the gate is
         * dropped and the real qualification is the shader compile+link plus
         * the FBO completeness check in VitaGl_Probe. The desktop path keeps
         * the original behaviour untouched.
         */
        if (!g_glewArbFragmentProgram) {
            MatchLog_Printf(3, "GL: Video driver does not support ARB_fragment_program.\n");
            return 0;
        }
#endif
    }
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &g_glMaxTextureSize);
    MatchLog_Printf(7, "GL: Max texture size %i.\n", g_glMaxTextureSize);
    g_glSysTex[0] = GlTex_Create();
    if (g_glSysTex[0] == NULL) {
        MatchLog_Printf(3, "GL: Could not create system texture.\n");
        goto fail;
    }
    g_glSysTex[1] = GlTex_Create();
    if (g_glSysTex[1] == NULL) {
        MatchLog_Printf(3, "GL: Could not create system texture.\n");
        goto fail;
    }
    glViewport(0, 0, w, h);
    if (framebuffers == 1) {
#ifdef MUGEN_VITA_GL
        /* Port fix: desktop calibration uses legacy shader built-ins and
         * immediate mode. Vita's explicit attributes use pixel-aligned quads
         * and normalized indices; do not run incompatible calibration. */
        g_glOffsetX = g_glOffsetY = 0.0f;
        g_glPalOffset = g_glRgbaOffsetX = g_glRgbaOffsetY = 0.0f;
        g_glIndexMode = 0;
        Log_Printf("GL: explicit Vita quad path, standard index sampling\n");
#else
#ifdef MUGEN_PS5
        uint64_t calibration_started = MugenPs5_LoadTick();
#endif
        Gl_DetectOffsets();
#ifdef MUGEN_PS5
        MugenPs5_LoadRecord(PS5_LOAD_CALIBRATION, calibration_started);
#endif
#endif
#ifdef MUGEN_PS5
        uint64_t shaders_started = MugenPs5_LoadTick();
#endif
        int shaders_loaded = Gl_LoadShaders();
#ifdef MUGEN_PS5
        MugenPs5_LoadRecord(PS5_LOAD_SHADERS, shaders_started);
#endif
        if (!shaders_loaded) {
            MatchLog_Printf(3, "GL: Could not load shaders.\n");
            goto fail;
        }
    }
    g_glProjection = 0;
    Gl_SetupView();
    glHint(GL_PERSPECTIVE_CORRECTION_HINT, GL_NICEST);
    g_gfxFlags |= 1;
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClearDepth(1.0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    g_glInitialized = 1;
    return 1;
fail:
    /* Port fix: release partial initialization too. */
    Gl_Deinit();
    return 0;
}

/* Deletes and frees a system texture (unless it is referenced). */
static void Glr_FreeSysTex(GlTex *tex)
{
    if (tex != NULL && GlTex_Delete(tex)) {
        free(tex);
    }
}

/* 0x0047A930: stops the renderer and logs the draw statistics. */
int Gl_Deinit(void)
{
#ifdef MUGEN_MODEL3D
    /* Port integration: shared model shaders/FBOs belong to this context. */
    Model_RendererQuit();
#endif
    /* Port fix: readiness does not describe partial ownership. */
    Gl_FreeShaders();
    Glr_FreeSysTex(g_glSysTex[1]);
    Glr_FreeSysTex(g_glSysTex[0]);
    g_glSysTex[0] = g_glSysTex[1] = NULL;
    /* Port addition (SFF memory plan, P3): cached stream textures belong to
     * this context. */
    GlBatch_Flush();
    Sff3_ForgetTextures();
    Glr_StreamDropAll(1);
    if (g_glFramebuffer != 0) {
        g_glewBindFramebufferEXT(GLR_FRAMEBUFFER, 0);
        g_glewDeleteFramebuffersEXT(1, &g_glFramebuffer);
    }
    g_glFramebuffer = 0;
    g_glBoundFramebuffer = 0;
    g_attachedTexture = g_attachedDepth = 0;
    memset(g_texFormatTex, 0, sizeof(g_texFormatTex));
    memset(g_texFormat, 0, sizeof(g_texFormat));
#ifdef MUGEN_VITA_GL
    VitaDiag_Log("GL CACHE skipped_uniform_sets=%llu skipped_texture_parameters=%llu\n",
                 g_vitaUniformSkips, g_vitaParameterSkips);
    memset(g_vitaPrograms, 0, sizeof(g_vitaPrograms));
    memset(g_vitaSamplers, 0, sizeof(g_vitaSamplers));
    g_vitaLastProgram = NULL;
    g_vitaLastSampler = NULL;
    g_vitaProgramNext = g_vitaSamplerNext = 0;
    g_vitaUniformSkips = g_vitaParameterSkips = 0;
#endif
    g_glInitialized = 0;
    Glr_FreePremultiply();
    Glr_StreamLog();
    MatchLog_Printf(7,
                    "GL draw statistics:\nSprite Texture: %llu\nSprite Stream : %llu\nPal Texture   : %llu\nPal "
                    "Stream    : %llu\nTex compress  : %llu\nMax used tex mem: %lluk\n",
                    g_glStatSpriteTexture, g_glStatSpriteStream, g_glStatPalTexture, g_glStatPalStream,
                    g_glStatTexCompress, g_glTexMemoryPeak >> 10);
    return 1;
}

/*
 * 0x0047AA00: the projection for the render target: orthographic (y down on
 * the screen, up in a framebuffer) or perspective (g_glProjection 1), then the
 * z scale.
 */
int Gl_SetupView(void)
{
    GlBatch_Flush();
    int h = g_targetHeight;
    int w = g_targetWidth;
    int bottom, top;

    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    if (g_glProjection == 0) {
        bottom = 0;
        top = h;
        if (g_glBoundFramebuffer == 0) {
            bottom = h;
            top = 0;
        }
        glOrtho(0.0, (double)w, (double)bottom, (double)top, g_glNear, g_glFar);
        glTranslated(0.0, 0.0, g_glNear * -2.0);
    } else if (g_glProjection == 1) {
        double nh = (double)-h;
        double nw = (double)-w;
        double a = nh * 0.25;
        double b = (double)h * 0.25;
        if (g_glBoundFramebuffer == 0) {
            double t = a;
            a = b;
            b = t;
        }
        glFrustum(nw * 0.25, (double)w * 0.25, a, b, g_glNear, g_glFar);
        glTranslated(0.5 * nw, nh * 0.5, g_glNear * -2.0);
    }
    glScaled(1.0, 1.0, g_glZScale);
    return 1;
}

/* 0x0047AB80: identity modelview moved by the detected sprite offset; no program in use. */
void Gl_ResetModelview(void)
{
    GlBatch_Flush();
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glTranslatef(g_glOffsetX, g_glOffsetY, 0.0f);
    if (g_glCurrentProgram != 0) {
        g_glewUseProgram(0);
        g_glCurrentProgram = 0;
    }
}

/* ---- sprites ---- */

/* PalFX colour terms of the programs: balance, add (/255), mul (/256). */
typedef struct GlrFx {
    float colorbal;
    float add[3];
    float mul[3];
} GlrFx;

static void Glr_FxTerms(const PalFx *fx, GlrFx *t)
{
    t->colorbal = (float)(fx->color * (1.0 / 256));
    t->add[0] = (float)(fx->add[0] / 255.0);
    t->add[1] = (float)(fx->add[1] / 255.0);
    t->add[2] = (float)(fx->add[2] / 255.0);
    t->mul[0] = (float)(fx->mul[0] * (1.0 / 256));
    t->mul[1] = (float)(fx->mul[1] * (1.0 / 256));
    t->mul[2] = (float)((1.0 / 256) * fx->mul[2]);
}

/*
 * Program variant of a quad: 0 plain, 1 add/mul, 2 colour balance or
 * inversion; + 6 for stretched / tinted quads.
 */
static int Glr_Variant(const PalFx *fx, const GlrFx *t, int special)
{
    int mode = 0;

    if (0.0f != t->add[0] || 0.0f != t->add[1] || 0.0f != t->add[2] || 1.0f != t->mul[0] || 1.0f != t->mul[1] ||
        1.0f != t->mul[2]) {
        mode = 1;
    }
    if (fx->invertall != 0 || 1.0f != t->colorbal) {
        mode = 2;
    }
    return mode + (special ? 6 : 0);
}

/* Sets the uniforms of a program. */
static void Glr_SetUniforms(const GlProgram *prog, const PalFx *fx, const GlrFx *t, const GlTex *tex,
                            const DrawParams *dp, int mask)
{
#if defined(MUGEN_VITA_GL) && MUGEN_VITA_RENDER_CACHE
    GlrVitaProgram *cached = Glr_VitaProgram(prog->program);
    GlrVitaUniforms values = {0};
    values.mask = mask != 0;
    memcpy(values.add, t->add, sizeof(values.add));
    memcpy(values.mul, t->mul, sizeof(values.mul));
    values.invert = fx->invertall;
    values.colorbal = t->colorbal;
    values.texsize[0] = (float)tex->w; values.texsize[1] = (float)tex->h;
    values.alpha = dp->alpha_src;
    if (cached != NULL && cached->samplers_valid && cached->uniforms_valid &&
        memcmp(&cached->uniforms, &values, sizeof(values)) == 0) {
        g_vitaUniformSkips++; return;
    }
    if (cached == NULL || !cached->samplers_valid) {
#endif
    g_glewUniform1i(prog->texunit0, 0);
    g_glewUniform1i(prog->texunit1, 1);
#if defined(MUGEN_VITA_GL) && MUGEN_VITA_RENDER_CACHE
        if (cached != NULL) cached->samplers_valid = 1;
    }
#endif
    g_glewUniform1i(prog->mask, mask != 0);
    g_glewUniform3f(prog->add, t->add[0], t->add[1], t->add[2]);
    g_glewUniform3f(prog->mul, t->mul[0], t->mul[1], t->mul[2]);
    g_glewUniform1i(prog->invertall, fx->invertall);
    g_glewUniform1f(prog->colorbal, t->colorbal);
    g_glewUniform2f(prog->texsize, (float)tex->w, (float)tex->h);
    g_glewUniform1f(prog->src_alphamul, dp->alpha_src);
#if defined(MUGEN_VITA_GL) && MUGEN_VITA_RENDER_CACHE
    if (cached != NULL) { cached->uniforms = values; cached->uniforms_valid = 1; }
#endif
}

/*
 * The four corners of a quad with texture coordinates; stretched quads use
 * projective coordinates for the bottom edge.
 */
#ifndef MUGEN_VITA_GL
static void Glr_QuadVertices(const float *v, const DrawParams *dp, float c0, float c1, int special)
{
    GlQuadVerts quad;
    GlQuad_Build(&quad, v, special, c0, c1, dp->top_offset, dp->bottom_offset, dp->width_ratio);
    for (int i = 0; i < quad.count; i++) {
        const float *tc = quad.tc[i];
        if (special && i >= 2) {
            g_glewMultiTexCoord4f(GLR_TEXTURE0, tc[0], tc[1], tc[2], tc[3]);
        } else {
            g_glewMultiTexCoord2f(GLR_TEXTURE0, tc[0], tc[1]);
        }
        glVertex2f(quad.pos[i][0], quad.pos[i][1]);
    }
}
#endif

/* Uses a program unless it is current. */
static void Glr_UseProgram(unsigned int program)
{
    if (g_glCurrentProgram != program) {
        g_glewUseProgram(program);
        g_glCurrentProgram = program;
    }
}

#ifdef MUGEN_PS5
enum { PS5_STARTUP_SPRITE_VARIANTS = 3 };
static unsigned char ps5_variant_attempted[2][GL_PROGRAM_COUNT];

/* The six normal 2D programs are linked at startup. A perspective program
 * is linked once on first use. During the pre-shader calibration, the old
 * fixed-function fallback must still run with program 0. */
static const GlProgram *Glr_Ps5SpriteProgram(int indexed, int variant)
{
    GlProgram *program = &(indexed ? g_glProgramsIndexed : g_glProgramsRgba)[variant];

    if (!g_glInitialized || variant < PS5_STARTUP_SPRITE_VARIANTS || program->program != 0) {
        return program;
    }
    if (!ps5_variant_attempted[indexed][variant]) {
        const char *family = indexed ? "indexed" : "rgba";
        ps5_variant_attempted[indexed][variant] = 1;
        if (Glr_LoadShader(g_glShaderDefines[variant], program, family, 0, NULL)) {
            Log_Printf("GL: linked deferred PS5 %s shader variant %d\n", family, variant);
        } else {
            Log_Printf("GL: unable to link deferred PS5 %s shader variant %d\n", family, variant);
        }
    }
    return program->program != 0 ? program : NULL;
}
#endif

/*
 * 0x0047ABD0: draws an RGBA sprite texture as the quad with corners
 * (x0, y0)..(x3, y3) (triangle strip order) through an "rgba" program for
 * the PalFX fx.
 */
void Gl_DrawQuadRgba(const PalFx *fx, GlTex *tex, float x0, float y0, float x1, float y1, float x2, float y2,
                     float x3, float y3, const DrawParams *dp)
{
    GlBatch_Flush();
    float v[8] = { x0, y0, x1, y1, x2, y2, x3, y3 };
    float c0, c1;
    int mask = dp->masked;
    int special = DrawParams_QuadSpecial(dp, &c0, &c1);
    GlrFx t;
    const GlProgram *prog;
    const GlrEffectProgram *effect = NULL;
    unsigned long long bp_start = BATCHPROF_NOW();
#ifdef MUGEN_VITA_GL
    unsigned long long vq;
#endif

    Glr_FxTerms(fx, &t);
    {
        const SpriteShaderAsset *asset = g_spriteShaderDraw != NULL ? SpriteShader_DrawAsset() : NULL;

        effect = Glr_SelectEffect(Glr_Variant(fx, &t, special), 0, asset);
    }
    if (effect == NULL && SpriteShader_FullScreen()) {
        /*
         * Port fix: a full-screen effect element is submitted as a white
         * carrier sprite stretched over the render target. Its effect has no
         * sprite to fall back to, and the stock program would paint that
         * carrier as a solid white rectangle over the fight -- so a failed
         * compile, a disabled ShaderSet or an unknown alias draws nothing
         * here. Nothing has been bound yet, so the draw is simply skipped.
         */
        return;
    }
#ifdef MUGEN_PS5
    prog = effect != NULL ? &effect->program : Glr_Ps5SpriteProgram(0, Glr_Variant(fx, &t, special));
    if (prog == NULL) return;
#else
    prog = effect != NULL ? &effect->program : &g_glProgramsRgba[Glr_Variant(fx, &t, special)];
#endif
    Glr_UseProgram(prog->program);
    if (effect != NULL) Glr_EffectUniforms(effect, dp);
    g_glewActiveTexture(GLR_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex->id);
    GlTex_SetParameter(tex, GL_TEXTURE_WRAP_S, special ? GL_REPEAT : GLR_CLAMP_TO_EDGE);
    GlTex_SetParameter(tex, GL_TEXTURE_WRAP_T, GLR_CLAMP_TO_EDGE);
    GlTex_SetParameter(tex, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    GlTex_SetParameter(tex, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    if (prog->program != 0) {
        Glr_SetUniforms(prog, fx, &t, tex, dp, mask);
    }
#ifdef MUGEN_VITA_GL
    if (prog->program != 0) {
        GlrVitaProgram *cached = Glr_VitaProgram(prog->program);
        vq = BATCHPROF_NOW();
        VitaGl_DrawQuad(&cached->vertex, v, special, c0, c1, dp);
        BatchProf_VitaQuad(BATCHPROF_NOW() - vq);
    }
#else
    glBegin(GL_TRIANGLE_STRIP);
    Glr_QuadVertices(v, dp, c0, c1, special);
    glEnd();
#endif
    Perf_CountDraw(2);      /* a sprite quad is two triangles */
    /* MUGEN_DEBUG: immediate mode has no vertex buffer to re-upload, so the
     * streamed-byte count is 0 here by definition; calls and vertices are the
     * comparable numbers. */
    BatchProf_Program(prog->program);
    BatchProf_Texture(0, (unsigned int)tex->id);
    BatchProf_Submit(1, 4, 0, 2, BATCHPROF_NOW() - bp_start);
    glDisable(GL_TEXTURE_2D);
}

/*
 * 0x0047B0D0: Gl_DrawQuadRgba for paletted sprites: an "indexed" program,
 * the sprite texture on unit 0 and the palette on unit 1.
 */
void Gl_DrawQuadIndexed(const PalFx *fx, GlTex *tex, GlTex *pal, float x0, float y0, float x1, float y1, float x2,
                        float y2, float x3, float y3, const DrawParams *dp)
{
    GlBatch_Flush();
    float v[8] = { x0, y0, x1, y1, x2, y2, x3, y3 };
    float c0, c1;
    int mask = dp->masked;
    int special = DrawParams_QuadSpecial(dp, &c0, &c1);
    GlrFx t;
    const GlProgram *prog;
    const GlrEffectProgram *effect = NULL;
    unsigned long long bp_start = BATCHPROF_NOW();
#ifdef MUGEN_VITA_GL
    unsigned long long vq;
#endif

    Glr_FxTerms(fx, &t);
    {
        const SpriteShaderAsset *asset = g_spriteShaderDraw != NULL ? SpriteShader_DrawAsset() : NULL;

        effect = Glr_SelectEffect(Glr_Variant(fx, &t, special), 1, asset);
    }
    if (effect == NULL && SpriteShader_FullScreen()) {
        /* A full-screen effect has no sprite to fall back to; see
         * Gl_DrawQuadRgba. */
        return;
    }
#ifdef MUGEN_PS5
    prog = effect != NULL ? &effect->program : Glr_Ps5SpriteProgram(1, Glr_Variant(fx, &t, special));
    if (prog == NULL) return;
#else
    prog = effect != NULL ? &effect->program : &g_glProgramsIndexed[Glr_Variant(fx, &t, special)];
#endif
    Glr_UseProgram(prog->program);
    if (effect != NULL) Glr_EffectUniforms(effect, dp);
    g_glewActiveTexture(GLR_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex->id);
    GlTex_SetParameter(tex, GL_TEXTURE_WRAP_S, special ? GL_REPEAT : GL_CLAMP);
    g_glewActiveTexture(GLR_TEXTURE1);
#ifdef MUGEN_VITA_GL
    glBindTexture(GL_TEXTURE_2D, pal->id);
#else
    glBindTexture(GL_TEXTURE_1D, pal->id);
#endif
    if (prog->program != 0) {
        Glr_SetUniforms(prog, fx, &t, tex, dp, mask);
    }
#ifdef MUGEN_VITA_GL
    if (prog->program != 0) {
        GlrVitaProgram *cached = Glr_VitaProgram(prog->program);
        vq = BATCHPROF_NOW();
        VitaGl_DrawQuad(&cached->vertex, v, special, c0, c1, dp);
        BatchProf_VitaQuad(BATCHPROF_NOW() - vq);
    }
#else
    glBegin(GL_TRIANGLE_STRIP);
    Glr_QuadVertices(v, dp, c0, c1, special);
    glEnd();
#endif
    Perf_CountDraw(2);      /* a sprite quad is two triangles */
    BatchProf_Program(prog->program);
    BatchProf_Texture(0, (unsigned int)tex->id);
    BatchProf_Texture(1, (unsigned int)pal->id);
    BatchProf_Submit(1, 4, 0, 2, BATCHPROF_NOW() - bp_start);
}

/* -1 for a set flip bit, 1 otherwise. */
static int Glr_FlipSign(unsigned int flip, unsigned int bit)
{
    return (flip & bit) ? -1 : 1;
}

#ifdef MUGEN_VITA_GL
/*
 * Port addition (PS Vita): stage3d.c draws the 3D stage model into a target
 * with the stage PalFX already applied, then composites it. The composite must
 * not apply that PalFX a second time, so it asks for this neutral one.
 */
static int g_glSuppressPalFx;
static PalFx g_glNeutralPalFx = { .color = 256, .mul = { 256, 256, 256 } };

void Gl_SetPalFxSuppressed(int on)
{
    g_glSuppressPalFx = on;
}
#endif

/* ---- bounded streaming texture cache (SFF memory plan, P3) ---- */

/*
 * Sprites that are not SPRITE_FORMAT_TEXTURE used to be uploaded into the one
 * system scratch texture before every draw. That was cheap while the SFF loader
 * decoded every image at load time, because such sprites were rare; with the
 * lazy policy (Sff_DecodeOnLoad) most images arrive here still encoded, and the
 * scratch path would decode and upload the same image again on every draw --
 * the per-frame re-upload that once cost the GLES path 300 ms a frame before
 * its own streaming cache existed (gles_render.c).
 *
 * Each distinct image therefore keeps a texture of its own while it is in use,
 * bounded by bytes rather than by slot count: eight slots can hold eight very
 * large images. The key is the image's own identity -- the encoded span of a
 * compressed sprite (spr->pixels, which lives as long as the set's data block)
 * or the pixel buffer of anything else -- plus format and extent. It is
 * deliberately NOT the decoded address from g_spriteDecompBuffer: that pool
 * recycles addresses (DecompBuffer_Alloc), so two different images can share
 * one, and a cache keyed on it hands back the wrong pixels (plan C1).
 *
 * Entries belong to the set owning their source, but tracking owners buys
 * little: character and stage changes are rare, so Gl_OnSpriteSetFreed drops
 * the cache whole. MUGEN_SFFTEXMB sets the budget in MiB (default 64).
 */
#define GLR_STREAM_MAX_ENTRIES 1024

typedef struct GlrStreamEntry {
    const void *source;
    int format;
    int w;
    int h;
    int bpp;
    GlTex *tex;
    unsigned long tick;
} GlrStreamEntry;

static GlrStreamEntry *g_glrStream;
static int g_glrStreamCount;
static int g_glrStreamCapacity;
static unsigned long g_glrStreamClock;
static size_t g_glrStreamBytes;
static size_t g_glrStreamPeak;
static size_t g_glrStreamBudget;
static unsigned long long g_glrStreamHits;
static unsigned long long g_glrStreamMisses;
static unsigned long long g_glrStreamEvictions;

/* Budget in bytes: MUGEN_SFFTEXMB MiB, or 64 MiB. */
static size_t Glr_StreamBudget(void)
{
    if (g_glrStreamBudget == 0) {
        const char *env = getenv("MUGEN_SFFTEXMB");
        long mb = env != NULL ? strtol(env, NULL, 10) : 0;

        if (mb < 1) {
            mb = 64;
        }
        g_glrStreamBudget = (size_t)mb * 1024u * 1024u;
    }
    return g_glrStreamBudget;
}

/* Frees one entry's texture: its bytes leave the cache and g_glTexMemory. */
static void Glr_StreamRelease(GlrStreamEntry *entry)
{
    if (entry->tex == NULL) {
        return;
    }
    if (entry->tex->size <= g_glrStreamBytes) {
        g_glrStreamBytes -= entry->tex->size;
    } else {
        g_glrStreamBytes = 0;
    }
    GlTex_Free(entry->tex);
    entry->tex = NULL;
}

/* Removes entry index, moving the last one into its place. */
static void Glr_StreamDrop(int index)
{
    Glr_StreamRelease(&g_glrStream[index]);
    g_glrStream[index] = g_glrStream[--g_glrStreamCount];
}

/*
 * Frees every cached entry. delete_gl 0 drops the GL names without calling into
 * a context that may already be gone.
 */
static void Glr_StreamDropAll(int delete_gl)
{
    int i;

    for (i = 0; i < g_glrStreamCount; i++) {
        if (!delete_gl && g_glrStream[i].tex != NULL) {
            g_glrStream[i].tex->id = 0;
        }
        Glr_StreamRelease(&g_glrStream[i]);
    }
    g_glrStreamCount = 0;
    g_glrStreamBytes = 0;
}

/* Whether one of set's own sprites stores `source` as its pixel buffer. */
static int Glr_SetOwnsPixel(SpriteSet *set, const void *source)
{
    KeyedArray *sprites = set->sprites;
    int i;

    if (sprites == NULL || sprites->data == NULL) {
        return 0;
    }
    for (i = 0; i < sprites->count; i++) {
        const Sprite *spr = (const Sprite *)(sprites->data + sprites->elem_size * i);

        if ((spr->owns_pixels || spr->format == SPRITE_FORMAT_ATLAS) && spr->pixels == source) {
            return 1;
        }
    }
    return 0;
}

/*
 * Port addition (SFF memory plan, P3): drops the entries whose key is a span of
 * this set's data block or a buffer one of its sprites owns. Everything else
 * stays -- in particular the cache survives the temporary render-target sets
 * Sprite_DrawGL creates for scaled sprites, which are freed every frame.
 */
void Gl_OnSpriteSetFreed(SpriteSet *set)
{
    GlBatch_Flush();
    const unsigned char *base = set != NULL ? (const unsigned char *)set->data : NULL;
    size_t bytes = SpriteSet_GetDataSourceSize(set);
    int i;

    if (!g_glInitialized) {
        /* The context is gone: forget the entries without GL deletes. */
        Glr_StreamDropAll(0);
        return;
    }
    for (i = g_glrStreamCount - 1; i >= 0; i--) {
        const unsigned char *source = g_glrStream[i].source;
        int drop = 0;

        if (base != NULL && (size_t)source >= (size_t)base &&
            (size_t)source < (size_t)base + bytes) {
            drop = 1;
        } else if (set != NULL && set->shared == NULL && Glr_SetOwnsPixel(set, source)) {
            drop = 1;
        }
        if (drop) {
            Glr_StreamDrop(i);
        }
    }
}

static GlrStreamEntry *Glr_StreamFind(const void *source, int format, int w, int h, int bpp)
{
    int i;

    for (i = 0; i < g_glrStreamCount; i++) {
        GlrStreamEntry *entry = &g_glrStream[i];

        if (SpriteTexKey_Matches(entry->source, entry->format, entry->w, entry->h, entry->bpp,
                                 source, format, w, h, bpp)) {
            entry->tick = ++g_glrStreamClock;
            return entry;
        }
    }
    return NULL;
}

/* Evicts the least recently used entry. */
static void Glr_StreamEvict(void)
{
    int i;
    int oldest = -1;
    unsigned long tick = 0;

    for (i = 0; i < g_glrStreamCount; i++) {
        if (oldest < 0 || g_glrStream[i].tick < tick) {
            oldest = i;
            tick = g_glrStream[i].tick;
        }
    }
    if (oldest >= 0) {
        Glr_StreamDrop(oldest);
        g_glrStreamEvictions++;
    }
}

/*
 * Records tex for source, evicting least recently used entries until the budget
 * can hold it. NULL when the record cannot be stored; the caller then frees tex
 * rather than leaking it.
 */
static GlrStreamEntry *Glr_StreamAdd(const void *source, int format, int w, int h, int bpp, GlTex *tex)
{
    size_t budget = Glr_StreamBudget();
    size_t bytes = tex->size;
    GlrStreamEntry *entry;

    /* One image larger than the whole budget is still drawn; it is evicted
     * before any other entry next time. */
    while (g_glrStreamCount > 0 && g_glrStreamBytes + bytes > budget) {
        Glr_StreamEvict();
    }
    if (g_glrStreamCount == g_glrStreamCapacity) {
        int capacity = g_glrStreamCapacity == 0 ? 64 : g_glrStreamCapacity * 2;
        GlrStreamEntry *grown;

        if (capacity > GLR_STREAM_MAX_ENTRIES) {
            capacity = GLR_STREAM_MAX_ENTRIES;
        }
        if (capacity <= g_glrStreamCapacity) {
            return NULL;
        }
        grown = realloc(g_glrStream, (size_t)capacity * sizeof(*grown));
        if (grown == NULL) {
            return NULL;
        }
        g_glrStream = grown;
        g_glrStreamCapacity = capacity;
    }
    entry = &g_glrStream[g_glrStreamCount++];
    entry->source = source;
    entry->format = format;
    entry->w = w;
    entry->h = h;
    entry->bpp = bpp;
    entry->tex = tex;
    entry->tick = ++g_glrStreamClock;
    g_glrStreamBytes += bytes;
    if (g_glrStreamBytes > g_glrStreamPeak) {
        g_glrStreamPeak = g_glrStreamBytes;
    }
    return entry;
}

/*
 * The texture holding sprite `sprite` of set, uploading it on first use and
 * applying Sprite_Init's downscale recipe when it does not fit the driver's
 * limit. NULL when the image cannot be decoded, uploaded or recorded.
 */
static GlTex *Glr_StreamTexture(SpriteSet *set, int sprite, Sprite *spr)
{
    GlrStreamEntry *entry;
    GlTex *tex;
    void *pixels;
    void *upload;
    void *scaled = NULL;
    int step_x = 1;
    int step_y = 1;
    int w = spr->w;
    int h = spr->h;
    int max_size;

    entry = Glr_StreamFind(spr->pixels, spr->format, spr->w, spr->h, spr->bpp);
    if (entry != NULL) {
        g_glrStreamHits++;
        return entry->tex;
    }
    g_glrStreamMisses++;
    pixels = Sprite_GetPixels(set, sprite);
    if (pixels == NULL) {
        return NULL;
    }
    upload = pixels;
    max_size = g_renderMode == RENDER_MODE_GL ? g_glMaxTextureSize : SPRITE_MAX_TEXTURE_SIZE;
    if (max_size > 0 && (w > max_size || h > max_size)) {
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
        scaled = Sprite_Downscale(pixels, w, h, step_x, step_y, spr->bpp);
        if (scaled == NULL) {
            return NULL;
        }
        upload = scaled;
        /* Same effect Sprite_Init gives a sprite it downscales at load time.
         * An assignment, not a multiply, keeps this correct when the image is
         * re-uploaded after an eviction. */
        spr->scale_x = (float)step_x;
        spr->scale_y = (float)step_y;
        w = spr->w / step_x;
        h = spr->h / step_y;
    }
    /* Port fix: reserve residency before asking the driver to allocate. */
    {
        size_t incoming;
        size_t budget = Glr_StreamBudget();
        size_t channels = spr->bpp <= 8 ? 1 : spr->bpp == 24 ? 3 : 4;
        if (!GlImage_Size(w, h, channels, NULL, &incoming)) {
            free(scaled);
            return NULL;
        }
        while (g_glrStreamCount > 0 &&
               (incoming > budget || g_glrStreamBytes > budget - incoming ||
                g_glrStreamCount >= GLR_STREAM_MAX_ENTRIES)) {
            Glr_StreamEvict();
        }
    }
    tex = GlTex_Create();
    if (tex == NULL) {
        free(scaled);
        return NULL;
    }
    if (!GlTex_Upload2D(h, spr->bpp, tex, upload, w)) {
        free(scaled);
        GlTex_Free(tex);
        return NULL;
    }
    free(scaled);
    if (Glr_StreamAdd(spr->pixels, spr->format, spr->w, spr->h, spr->bpp, tex) == NULL) {
        GlTex_Free(tex);
        return NULL;
    }
    return tex;
}

static void Glr_SpriteBlend(int blend, const DrawParams *dp)
{
    if (blend != 0) {
        glEnable(GL_BLEND);
#ifdef MUGEN_VITA_GL
        /* Port approximation: vitaGL rejects GL_CONSTANT_ALPHA. Use the
         * documented additive destination instead of retaining stale state. */
        glBlendFunc(GL_ONE, GL_ONE);
#else
        glBlendFunc(GL_ONE, GLR_CONSTANT_ALPHA);
#endif
        g_glewBlendColor(dp->alpha_src, dp->alpha_src, dp->alpha_src, dp->alpha_dst);
        if (blend == BLEND_ADD) {
            double sum;
            g_glewBlendEquation(GLR_FUNC_ADD);
            sum = (double)dp->alpha_src + dp->alpha_dst;
            if ((double)0.999f <= sum && sum <= (double)1.001f) {
                glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            }
        } else if (blend == BLEND_SUB) {
            g_glewBlendEquation(GLR_FUNC_REVERSE_SUBTRACT);
        }
    } else if (dp->masked != 0) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        g_glewBlendEquation(GLR_FUNC_ADD);
    }
}

#ifndef MUGEN_VITA_GL
/* GL2 compatibility profile. Send one triangle list per consecutive run.
 * Four secondary texture coordinate attributes carry each sprite's original
 * modelview to the shader, so transforms can vary within the same draw. */
typedef struct AtlasDraw {
    float mv[16], rect[4];
} AtlasDraw;

static AtlasDraw pending[128];
static int pending_count;
static struct {
    GlTex *page, *palette;
    GlProgram *program;
    GlrFx terms;
    PalFx fx;
    DrawParams dp;
    int blend, depth;
} material;

void GlBatch_Flush(void)
{
    int count = pending_count;
    if (!count) return;
    pending_count = 0;
    GlTex *tex = material.page;
    Glr_UseProgram(material.program->program);
    g_glewActiveTexture(GLR_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex->id);
    int filter = material.palette ? GL_NEAREST : GL_LINEAR;
    GlTex_SetParameter(tex, GL_TEXTURE_MIN_FILTER, filter);
    GlTex_SetParameter(tex, GL_TEXTURE_MAG_FILTER, filter);
    GlTex_SetParameter(tex, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    GlTex_SetParameter(tex, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    if (material.palette) {
        g_glewActiveTexture(GLR_TEXTURE1);
        glBindTexture(GL_TEXTURE_1D, material.palette->id);
    }
    Glr_SpriteBlend(material.blend, &material.dp);
    Glr_SetUniforms(material.program, &material.fx, &material.terms, tex, &material.dp, material.dp.masked);
    glBegin(GL_TRIANGLES);
    for (int i = 0; i < count; ++i) {
        const float *r = pending[i].rect;
        static const unsigned corners[] = {0,1,2,2,1,3};
        g_glewMultiTexCoord4f(GLR_TEXTURE1, r[0],r[1],r[2],r[3]);
        for (int k = 0; k < 4; ++k) {
            const float *v = pending[i].mv + 4*k;
            g_glewMultiTexCoord4f(GLR_TEXTURE0+2+k, v[0],v[1],v[2],v[3]);
        }
        for (int j = 0; j < 6; ++j) {
            float x = (float)(corners[j]&1), y = (float)(corners[j]>>1);
            g_glewMultiTexCoord2f(GLR_TEXTURE0, x, y);
            glVertex2f(x*r[2], y*r[3]);
        }
    }
    glEnd();
    if (!material.palette) glDisable(GL_TEXTURE_2D);
    if (material.blend || material.depth == 32) glDisable(GL_BLEND);
    Perf_CountDraw(2*count);
    BatchProf_Program(material.program->program);
    BatchProf_Texture(0, tex->id);
    if (material.palette) BatchProf_Texture(1, material.palette->id);
    BatchProf_Submit(count, 6*count, 0, 2*count, 0);
}

static void Glr_QueueAtlas(GlTex *tex, GlTex *pal, const float rect[4], const PalFx *fx,
                           const DrawParams *dp, int blend, int depth)
{
    GlrFx terms;
    Glr_FxTerms(fx, &terms);
    if (pending_count && (pending_count == 128 || material.page != tex ||
        material.palette != pal || material.blend != blend || material.dp.masked != dp->masked ||
        material.dp.alpha_src != dp->alpha_src || material.dp.alpha_dst != dp->alpha_dst ||
        material.fx.invertall != fx->invertall || memcmp(&terms, &material.terms, sizeof(terms))))
        GlBatch_Flush();
    if (!pending_count) {
        material.page = tex; material.palette = pal;
        material.program = pal ? &atlas_indexed : &atlas_rgba;
        material.fx = *fx; material.terms = terms; material.dp = *dp;
        material.depth = depth;
        material.blend = blend;
    }
    memcpy(pending[pending_count].rect, rect, sizeof(pending[0].rect));
    glGetFloatv(GL_MODELVIEW_MATRIX, pending[pending_count].mv);
    ++pending_count;
    static int batch = -1;
    if (batch < 0) {
        const char *v = getenv("MUGEN_SPRITEBATCH");
        batch = !v || strcmp(v, "0") != 0;
    }
    if (!batch) GlBatch_Flush();
}
#endif

/*
 * Reports the streaming cache at shutdown. Opt-in (MUGEN_SFFTEXLOG=1) because
 * a default mugen.log must stay comparable with the original's.
 */
static void Glr_StreamLog(void)
{
    const char *env = getenv("MUGEN_SFFTEXLOG");

    if (env == NULL || env[0] != '1' || (g_glrStreamHits == 0 && g_glrStreamMisses == 0)) {
        return;
    }
    Log_Printf("SFF stream textures: hit %llu miss %llu evict %llu peak %luk budget %luk\n",
               g_glrStreamHits, g_glrStreamMisses, g_glrStreamEvictions,
               (unsigned long)(g_glrStreamPeak >> 10), (unsigned long)(Glr_StreamBudget() >> 10));
}

/*
 * 0x0047B830: draws a sprite with the draw parameters: the sprite (a texture,
 * or uploaded into the streaming cache) and its palette (likewise) go through
 * the programs, transformed by the modelview built from dp, with blending set
 * from dp.
 */
void Gl_DrawSprite(int sprite, const DrawParams *dp, SpriteSet *set)
{
    Sprite *spr = Glr_SpriteAt(set, sprite);
    GlTex *tex = g_glSysTex[0];
    GlTex *pal_tex = g_glSysTex[1];
    float m[16] = { 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f };
    int sx1 = Glr_FlipSign(dp->flip, DRAW_FLIP_H);
    int sy1 = Glr_FlipSign(dp->flip, DRAW_FLIP_V);
    int sx2 = Glr_FlipSign(dp->flip2, DRAW_FLIP_H);
    int sy2 = Glr_FlipSign(dp->flip2, DRAW_FLIP_V);
    int blend = dp->blend;
    int blended = blend != 0;
    int paletted = spr->bpp <= 8;
    int rgba32 = spr->bpp == 32;
    int w, h;
    float v[8];
    PalFx *fx;

    if (0.0f == dp->scale2_x || 0.0f == dp->scale2_y || 0.0f == dp->scale_x || 0.0f == dp->scale_y) {
        return;
    }
    w = spr->w;
    h = spr->h;
#ifndef MUGEN_VITA_GL
    /* Declared here rather than above: the atlas bypass below is the only
     * reader, so the Vita build (which has no such path) does not carry an
     * unused variable. */
    int special;
    float rect[4], c0, c1;
    GlTex *page = NULL;
    special = DrawParams_QuadSpecial(dp, &c0, &c1);
    /*
     * Port integration: a ShaderSet effect replaces the stock fragment body and
     * samples the sprite itself, so it needs the sprite's own texture and plain
     * UVs. An atlased sprite is addressed through the queued rectangle and the
     * shared page, which the effect program does not read -- so an effect draw
     * bypasses the atlas and streams the sprite instead.
     */
    if (g_spriteShaderDraw == NULL && spr->format == SPRITE_FORMAT_ATLAS &&
        (paletted ? atlas_indexed.program : atlas_rgba.program) && !special)
        page = Sff3_Texture(spr, rect);
    if (page) tex = page;
    else
#endif
    if (spr->format == SPRITE_FORMAT_TEXTURE) {
        g_glStatSpriteTexture++;
        tex = spr->pixels;
    } else {
        GlTex *streamed = Glr_StreamTexture(set, sprite, spr);

        if (streamed != NULL) {
            tex = streamed;
        } else {
            /* Refused only when the record cannot be stored or the upload
             * failed; the scratch texture still gets the sprite drawn. */
            void *pixels = Sprite_GetPixels(set, sprite);

            if (pixels == NULL || !GlTex_Upload2D(h, spr->bpp, tex, pixels, w)) {
                return;
            }
        }
        g_glStatSpriteStream++;
    }
    if (paletted) {
        Palette *pal = SpriteSet_GetPaletteConverted(set, spr->pal_index);
        if (!pal) return;
        if (pal->is_texture == 1) {
            g_glStatPalTexture++;
            pal_tex = pal->data;
        } else {
            int n = pal->count;
            const void *colors = pal->is_texture == 0 ? pal->data : NULL;
            if (n == 0x100) {
                GlTex_UploadRGBA(1, 0x100, pal_tex, colors);
            } else if (n < 0x100) {
                unsigned char padded[0x100 * 4];
                memcpy(padded, colors, n * 4);
                memset(padded + n * 4, 0, (0x100 - n) * 4);
                GlTex_UploadRGBA(1, 0x100, pal_tex, padded);
            }
            g_glStatPalStream++;
        }
    }
#ifdef MUGEN_VITA_GL
    fx = g_glSuppressPalFx ? &g_glNeutralPalFx : PalFx_GetApplied();
#else
    fx = PalFx_GetApplied();
#endif
#ifdef MUGEN_DEBUG
    /* Nominal scaled area of this quad, for the 2D demand report: no clipping,
     * rotation, perspective or overdraw is taken into account. */
    BatchProf_QuadArea((double)w * (double)h *
                       fabs((double)dp->scale_x * dp->scale2_x * spr->scale_x) *
                       fabs((double)dp->scale_y * dp->scale2_y * spr->scale_y));
#endif
    if (fx->invertall != 0) {
        /* Inversion through blending: add <-> subtract with negated offsets. */
        int swap = 0;
        if (blend == BLEND_ADD) {
            if (1.0f == dp->alpha_dst) {
                blend = BLEND_SUB;
                swap = 1;
            }
        } else if (blend == BLEND_SUB) {
            blend = BLEND_ADD;
            swap = 1;
        }
        if (swap) {
            fx->add[0] = -fx->add[0];
            fx->invertall = 0;
            fx->add[1] = -fx->add[1];
            fx->add[2] = -fx->add[2];
        }
    }

    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    if (paletted) {
        glTranslatef(g_glPalOffset, g_glPalOffset, 0.0f);
    } else {
        glTranslatef(g_glRgbaOffsetX, g_glRgbaOffsetY, 0.0f);
    }
    if ((double)(sx2 * sx1) * dp->scale2_x * dp->scale_x < 0.0) {
        glTranslatef(0.99999899f, 0.0f, 0.0f);
    }
    if ((double)(sy2 * sy1) * dp->scale2_y * dp->scale_y < 0.0) {
        glTranslatef(0.0f, 0.99999899f, 0.0f);
    }
    glTranslatef(dp->x, dp->y, 0.0f);
    glScalef((float)((double)sx2 * dp->scale2_x), (float)((double)sy2 * dp->scale2_y), 1.0f);
    glRotatef(dp->angle_y, 1.0f, 0.0f, 0.0f);
    glRotatef(dp->angle_z, 0.0f, 1.0f, 0.0f);
    glRotatef(-dp->angle, 0.0f, 0.0f, 1.0f);
    m[4] = dp->shear_x;
    m[1] = dp->shear_y;
    glMultMatrixf(m);
    glScalef((float)((double)sx1 * dp->scale_x), (float)((double)sy1 * dp->scale_y), 1.0f);
    glTranslatef((float)-spr->x, (float)-spr->y, 0.0f);

#ifndef MUGEN_VITA_GL
    if (page) {
        Glr_QueueAtlas(page, paletted ? pal_tex : NULL, rect, fx, dp, blend, spr->bpp);
        return;
    }
#endif
    GlBatch_Flush();
    Glr_SpriteBlend(blend, dp);

    GlQuad_Corners(v, w, h, dp->width_ratio, dp->width_anchor);
    if (paletted) {
        Gl_DrawQuadIndexed(fx, tex, pal_tex, v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], dp);
    } else {
        Gl_DrawQuadRgba(fx, tex, v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], dp);
    }
    if (blended || rgba32) {
        glDisable(GL_BLEND);
    }
}

/*
 * 0x0047B5C0: draws a sprite with the OpenGL renderer. With g_glSpriteBufferFlags & 3
 * == 3, scaled or rotated (other than by multiples of 90 degrees) paletted
 * sprites are first drawn at their size into a buffer, which is then drawn
 * with the draw parameters.
 */
void Sprite_DrawGL(SpriteSet *set, int sprite, const DrawParams *dp)
{
    Sprite *spr = Glr_SpriteAt(set, sprite);
    SpriteSet *target, *buf;
    int target_sprite, cx1, cy1, cx2, cy2;
    float saved_sx, saved_sy, scale;
    DrawParams first;
    Sprite *bspr;

    if ((g_glSpriteBufferFlags & 3) == 3 && spr->bpp <= 8) {
        double a;
        unsigned long long bp_pass1_start;
        scale = (float)fabs((double)dp->scale_x * spr->scale_x * dp->scale2_x);
        if (!(scale != 1.0f)) {
            scale = (float)fabs((double)spr->scale_y * dp->scale_y * dp->scale2_y);
            if (!(scale != 1.0f)) {
                a = dp->angle / 90.0;
                if ((double)Ftol(a) == a) {
                    Gl_DrawSprite(sprite, dp, set);
                    return;
                }
            }
        }
        target = g_renderTarget;
        target_sprite = g_renderTargetSprite;
        cx1 = g_clipX1;
        cy1 = g_clipY1;
        cx2 = g_clipX2;
        cy2 = g_clipY2;
        memset(&first, 0, sizeof(first));
        first.scale2_y = 1.0f;
        first.scale2_x = 1.0f;
        first.scale_y = 1.0f;
        first.scale_x = 1.0f;
        first.alpha_src = 1.0f;
        first.bottom_stretch = 1.0f;
        first.top_stretch = 1.0f;
        first.flags = 0xFFFF;
        first.width_ratio = 1.0f;
        first.masked = 1;
        first.width_anchor = 0.5f;
        bp_pass1_start = BATCHPROF_NOW();
        buf = Screen_Create(g_videoDepth, spr->w, spr->h);
        if (buf == NULL) {
            MatchLog_Printf(5, "DrawSprite: could not allocate pass 1 buffer\n");
            return;
        }
        Gfx_SetRenderTarget(buf, 0);
        g_gfxClear(0);
        saved_sx = spr->scale_x;
        saved_sy = spr->scale_y;
        bspr = Glr_SpriteAt(buf, 0);
        spr->scale_y = 1.0f;
        spr->scale_x = 1.0f;
        first.x = (float)spr->x;
        first.y = (float)spr->y;
        const SpriteShaderState *effect = g_spriteShaderDraw;
        g_spriteShaderDraw = NULL;
        Gl_DrawSprite(sprite, &first, set);
        g_spriteShaderDraw = effect;
        Gfx_SetRenderTarget(target, target_sprite);
        Gfx_SetClipRect(cx1, cy1, cx2, cy2);
        spr->scale_x = saved_sx;
        spr->scale_y = saved_sy;
        bspr->x = spr->x;
        bspr->y = spr->y;
        bspr->scale_x = spr->scale_x;
        bspr->scale_y = spr->scale_y;
        Gl_DrawSprite(0, dp, buf);
        if (g_renderTarget == buf) {
            Gfx_SetRenderTarget(NULL, 0);
            g_renderTarget = NULL;
            g_renderTargetSprite = 0;
        }
        SpriteSet_Free(buf);
        BatchProf_Pass1(1, BATCHPROF_NOW() - bp_pass1_start);
        return;
    }
    Gl_DrawSprite(sprite, dp, set);
}

/* ---- clip rectangle, capture, render targets ---- */

/* 0x0047BEE0: the clip rectangle as the scissor box (disabled for the whole target). */
void Gl_ApplyClipRect(void)
{
    GlBatch_Flush();
    if (g_clipX1 == 0 && g_clipY1 == 0 && g_clipX2 == g_targetWidth && g_clipY2 == g_targetHeight) {
        glDisable(GL_SCISSOR_TEST);
        return;
    }
    glEnable(GL_SCISSOR_TEST);
    if (g_glBoundFramebuffer == 0) {
        glScissor(g_clipX1, g_targetHeight - g_clipY2, g_clipX2 - g_clipX1, g_clipY2 - g_clipY1);
    } else {
        glScissor(g_clipX1, g_clipY1, g_clipX2 - g_clipX1, g_clipY2 - g_clipY1);
    }
}

/* 0x0047BF90: g_gfxCapture of the OpenGL renderer: the whole render target. */
void *Gl_Capture(void)
{
    GlBatch_Flush();
    return Gl_ReadPixels(g_targetWidth, g_targetHeight);
}

/*
 * 0x0047BFB0: malloc'ed RGBA pixels of the bottom w x h of the render target
 * (top-down; alpha forced to 255). NULL when memory runs out.
 */
unsigned char *Gl_ReadPixels(int w, int h)
{
    size_t row, size, i;
    int y0, n;
    unsigned char *buf, *tmp;
    if (!GlImage_Size(w, h, 4, &row, &size) || w > g_targetWidth || h > g_targetHeight) return NULL;
    Glr_ClearErrors();
    y0 = g_targetHeight - h;
    buf = malloc(size);
    if (buf == NULL) return NULL;
    tmp = malloc(row);
    if (tmp == NULL) { free(buf); return NULL; }
    if (g_glBoundFramebuffer == 0) glReadBuffer(GL_BACK);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
#ifdef MUGEN_PS5
    uint64_t readback_started = MugenPs5_LoadTick();
#endif
    glReadPixels(0, y0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, buf);
#ifdef MUGEN_PS5
    MugenPs5_LoadRecord(PS5_LOAD_READBACK, readback_started);
#endif
    /* Port fix: never publish unwritten pixels after a readback failure. */
    if (Glr_LastError() != GL_NO_ERROR) {
        free(tmp); free(buf); return NULL;
    }
    if (g_glBoundFramebuffer == 0) {
        unsigned char *top = buf;
        unsigned char *bottom = buf + (size_t)(h - 1) * row;
        for (n = h / 2; n > 0; n--) {
            memcpy(tmp, bottom, row); memcpy(bottom, top, row); memcpy(top, tmp, row);
            top += row; bottom -= row;
        }
    }
    for (i = 3; i < size; i += 4) buf[i] = 0xFF;
    free(tmp);
    return buf;
}

/*
 * 0x0047C100: a w x h render target texture of depth bits (24 or 32) with a
 * depth renderbuffer; NULL for lower depths and on failure.
 */
GlTex *GlVbuf_Alloc(int depth, int w, int h)
{
    GlTex *tex;

    if (depth <= 16) {
        MatchLog_Printf(3, "GL_VbufAlloc does not support coldepth %i\n", depth);
        return NULL;
    }
    tex = calloc(1, sizeof(GlTex));
    if (tex == NULL) {
        g_outOfMemory = 1;
        return NULL;
    }
    if (!GlTex_Init(tex) || !GlTex_Upload2D(h, depth, tex, NULL, w)) {
        if (GlTex_Delete(tex)) {
            free(tex);
        }
        return NULL;
    }
    if (!GlTex_AllocDepth(tex)) {
        GlTex_Free(tex);
        return NULL;
    }
    return tex;
}

/* 0x0047C1A0: renders to vbuf (NULL: the window), with the viewport and projection for it. */
int GlVbuf_Bind(GlTex *vbuf)
{
    GlBatch_Flush();
    int w, h;

    if (vbuf == NULL) {
        if (!Gl_AttachFramebuffer(0, 0)) return 0;
        h = g_videoHeight;
        w = g_videoWidth;
        g_glBoundFramebuffer = 0;
    } else {
        if (!Gl_AttachFramebuffer(vbuf->id, vbuf->depth)) return 0;
        h = vbuf->h;
        w = vbuf->w;
    }
    glViewport(0, 0, w, h);
    Gl_SetupView();
    return 1;
}

/*
 * 0x0047C1F0: g_gfxPresent of the OpenGL renderer: draws the screen buffer
 * (a texture sprite) to the window at (x, y), w x h (0 x 0: its size), lets
 * g_gfxPrePresent draw over the result, then swaps / flips and clears.
 */
void Gl_Present(SpriteSet *set, int sprite, float x, float y, float w, float h)
{
#ifdef MUGEN_VITA_GL
    /* Port addition (Esaka stall diagnosis): timers for the parts of
     * presentation that had none, plus the whole call. Instrumentation only --
     * nothing drawn, sized or ordered changes.
     *
     * BLIT now starts after the initial glClear instead of before it, so
     * `clear` and `blit` no longer overlap and the parts sum to the total. */
    Uint64 vita_total = SDL_GetPerformanceCounter();
    Uint64 vita_start = vita_total, vita_clear = 0, vita_pre = 0, vita_post = 0;
#endif
    int cleared = 0;
    GlBatch_Flush();
    if (set != NULL) {
        Sprite *spr = Glr_SpriteAt(set, sprite);
        SpriteSet *target;
        int target_sprite;
        DrawParams dp;
        if (spr == NULL || spr->format != SPRITE_FORMAT_TEXTURE) {
            return;
        }
        if (0.0f == w && 0.0f == h) {
            w = (float)spr->w;
            h = (float)spr->h;
        }
        target = g_renderTarget;
        target_sprite = g_renderTargetSprite;
        Gfx_SetRenderTarget(NULL, 0);
#ifdef MUGEN_VITA_GL
        Perf_VitaSpan(PERF_VITA_PRESENT_BIND, vita_start);
        vita_start = SDL_GetPerformanceCounter();
#endif
        glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
        glClearDepth(1.0);
        glDisable(GL_SCISSOR_TEST);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
#ifdef MUGEN_VITA_GL
        cleared = 1;
        vita_clear = SDL_GetPerformanceCounter() - vita_start;
        vita_start = SDL_GetPerformanceCounter();
#endif
        DrawParams_Init(&dp);
        dp.x = x;
        dp.y = y;
        dp.flags |= 9;
        dp.masked = 0;
        dp.scale_x = (float)((double)w / spr->w);
        dp.scale_y = (float)((double)h / spr->h);
        Sprite_DrawGL(set, sprite, &dp);
#ifdef MUGEN_VITA_GL
        Perf_VitaSpan(PERF_VITA_PRESENT_BLIT, vita_start);
        vita_start = SDL_GetPerformanceCounter();
#endif
        Gfx_SetRenderTarget(target, target_sprite);
#ifdef MUGEN_VITA_GL
        Perf_VitaSpan(PERF_VITA_PRESENT_RESTORE, vita_start);
#endif
    }
    if (g_gfxPrePresent != NULL) {
        SpriteSet *target = g_renderTarget;
        int target_sprite = g_renderTargetSprite;
#ifdef MUGEN_VITA_GL
        vita_start = SDL_GetPerformanceCounter();
#endif
        g_gfxPrePresent(NULL, 0);
        Gfx_SetRenderTarget(target, target_sprite);
#ifdef MUGEN_VITA_GL
        Perf_VitaSpan(PERF_VITA_PRESENT_PREPRESENT, vita_start);
        vita_pre = SDL_GetPerformanceCounter() - vita_start;
#endif
    }
    if (g_videoFlags & VIDEO_HWBLIT) {
        if (g_videoSdlFlags & DISPLAY_DOUBLEBUF) {
            if (g_renderMode == RENDER_OPENGL || g_renderMode == RENDER_OPENGL_SCREEN) {
                Video_SwapBuffers();
            } else {
                Sdl2_Flip();
            }
        }
        /*
         * Port fix (PS Vita): the post-flip clear is skipped when the window
         * was already cleared above, which is the normal path.
         *
         * The original clears the back buffer after the flip. Measured on
         * hardware, that clear took ~1009 ms per occurrence -- 60 vblanks --
         * with every other phase of the present under 1 ms, 23 times in a
         * 29-second match. That is why a 2D stage averaged 12 fps; it was never
         * about the 3D model.
         *
         * The leading explanation, not a proven one: the clear begins a new
         * scene on the display framebuffer immediately after the swap queued
         * the flip, and a scene begin there waits for the display. The timers
         * are wall-clock spans and localise the wait to this call; they cannot
         * show which call inside the driver blocked.
         *
         * The clear is redundant either way: Gl_Present already clears colour
         * and depth before blitting the screen buffer, and the next frame's
         * scene begins in Gfx_SetRenderTarget() after the frame limiter has
         * waited, so that wait moves to the limiter instead of blocking here.
         * Confirmed on hardware: no present above 100 ms remained, and the 2D
         * stage went from 11.84 to 59.47 drawn fps.
         *
         * Kept for the set == NULL / non-texture path, where the clear above
         * did not run. On the desktop builds `cleared` is never set, so this is
         * the original clear, unchanged.
         */
        if (!cleared) {
            glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
            glClearDepth(1.0);
            glDisable(GL_SCISSOR_TEST);
#ifdef MUGEN_VITA_GL
            vita_start = SDL_GetPerformanceCounter();
#endif
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
#ifdef MUGEN_VITA_GL
            Perf_VitaSpan(PERF_VITA_PRESENT_POSTCLEAR, vita_start);
            vita_post = SDL_GetPerformanceCounter() - vita_start;
#endif
        }
    }
#ifdef MUGEN_VITA_GL
    Perf_VitaPresentParts(Perf_UsOf(vita_clear), Perf_UsOf(vita_pre), Perf_UsOf(vita_post),
                          Perf_UsOf(SDL_GetPerformanceCounter() - vita_total));
#endif
}

/*
 * 0x0047C3B0: attaches texture (and depth renderbuffer) to the renderer's
 * framebuffer object and binds it; texture 0 binds the window. Logs an
 * incomplete framebuffer.
 */
int Gl_AttachFramebuffer(unsigned int texture, unsigned int depth)
{
    GlBatch_Flush();
    GLint previous = 0;
    int previous_bound = g_glBoundFramebuffer;
    GLenum status;
    Glr_ClearErrors();
    glGetIntegerv(GL_FRAMEBUFFER_BINDING_EXT, &previous);
    if (texture == 0) {
        g_glewBindFramebufferEXT(GLR_FRAMEBUFFER, 0);
        if (Glr_LastError() == GL_NO_ERROR) { g_glBoundFramebuffer = 0; return 1; }
        g_glewBindFramebufferEXT(GLR_FRAMEBUFFER, (unsigned int)previous);
        return 0;
    }
    if (g_glFramebuffer == 0) g_glewGenFramebuffersEXT(1, &g_glFramebuffer);
    if (g_glFramebuffer == 0) return 0;
    g_glewBindFramebufferEXT(GLR_FRAMEBUFFER, g_glFramebuffer);
    g_glewFramebufferTexture2DEXT(GLR_FRAMEBUFFER, GLR_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    g_glewFramebufferRenderbufferEXT(GLR_FRAMEBUFFER, GLR_DEPTH_ATTACHMENT, GLR_RENDERBUFFER, depth);
    status = g_glewCheckFramebufferStatusEXT(GLR_FRAMEBUFFER);
    if (Glr_LastError() != GL_NO_ERROR || status != GLR_FRAMEBUFFER_COMPLETE) {
        MatchLog_Printf(3, "Framebuffer status %i\n", status);
        /* Port fix: undo attachments too when reusing the currently bound FBO. */
        g_glewFramebufferTexture2DEXT(GLR_FRAMEBUFFER, GLR_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_attachedTexture, 0);
        g_glewFramebufferRenderbufferEXT(GLR_FRAMEBUFFER, GLR_DEPTH_ATTACHMENT, GLR_RENDERBUFFER, g_attachedDepth);
        g_glewBindFramebufferEXT(GLR_FRAMEBUFFER, (unsigned int)previous);
        g_glBoundFramebuffer = previous_bound;
        return 0;
    }
    g_attachedTexture = texture; g_attachedDepth = depth;
    g_glBoundFramebuffer = (int)g_glFramebuffer;
    return 1;
}

/* ---- shaders ---- */

/*
 * 0x0047C460: a malloc'ed copy of the shader source src with defines
 * replacing its marker (src as it is without the mark).
 *
 * The marker and the replacement live in src/shader_src.h: the GLES loader
 * inserts into the same marker in the same shader families, so the two must
 * not drift apart.
 */
char *Gl_InsertDefines(const char *src, const char *defines)
{
    return ShaderSrc_InsertDefines(src, defines);
}

#ifndef MUGEN_VITA_GL
/* path = "data/" name ext, as the original builds it with strncat. Desktop
 * only: the Vita never opens a data/ shader, so it has no path to build. */
static void Glr_ShaderPath(char *path, const char *name, const char *ext)
{
    size_t len;

    path[0] = '\0';
    strncat(path, "data/", MAX_PATH - 1);
    len = strlen(path);
    if (MAX_PATH - len > 1) {
        strncat(path, name, MAX_PATH - 1 - len);
    }
    len = strlen(path);
    if (MAX_PATH - len > 1) {
        strncat(path, ext, MAX_PATH - 1 - len);
    }
}
#endif

/* Creates and compiles a shader from src (freed). */
static unsigned int Glr_CompileShader(unsigned int type, char *src)
{
    const char *p = src;
    unsigned int shader;
    GLint compiled = 0;
#ifdef MUGEN_VITA_GL
    GLenum compile_error;
    /* Port fix: distinguish a missing runtime compiler from shader errors. */
    Glr_ClearErrors();
    Log_Printf("GL: compiling Vita %s shader\n", type == GLR_VERTEX_SHADER ? "vertex" : "fragment");
#endif
    shader = g_glewCreateShader(type);
    if (shader != 0) {
        g_glewShaderSource(shader, 1, &p, NULL);
        g_glewCompileShader(shader);
        g_glewGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
#ifdef MUGEN_VITA_GL
        /* Vita shader and program integers occupy separate namespaces. */
        Glr_LogObject(shader, 1);
#else
        Gl_LogInfo(shader);
#endif
    }
#ifdef MUGEN_VITA_GL
    compile_error = Glr_LastError();
    if (compile_error != GL_NO_ERROR) compiled = 0;
    VitaDiag_Log("GAME COMPILE type=0x%X ok=%i error=0x%X\n",type,(int)compiled,(unsigned)compile_error);
    if (!compiled) {
        Log_Printf("GL: Vita %s shader compilation failed (GL error 0x%X)\n",
                   type == GLR_VERTEX_SHADER ? "vertex" : "fragment", (unsigned)compile_error);
        if (compile_error == GL_INVALID_OPERATION) {
            Log_Printf("GL: runtime compiler unavailable or rejected the operation; check "
                       "ur0:/data/libshacccg.suprx (or ur0:/data/external/libshacccg.suprx)\n");
        }
    }
#endif
    free(src);
    if (!compiled) {
        if (shader != 0) g_glewDeleteShader(shader);
        return 0;
    }
    return shader;
}

#ifndef MUGEN_VITA_GL
/* Only adapt the two stock GLSL 1.20 shader pairs. A replacement shader
 * can use arbitrary coordinates, texture sizes or lookup functions. */
static uint32_t shader_fingerprint(const char *text)
{
    uint32_t h = 2166136261u;
    while (*text) {
        unsigned char c = (unsigned char)*text++;
        if (c != '\r') h = (h ^ c) * 16777619u;
    }
    return h;
}

static char *atlas_fragment(const char *src, int indexed)
{
    const char *sample = "texture2D(texunit0, gl_TexCoord[0].st)";
    const char *replacement = indexed ?
        "texture2D(texunit0, (gl_TexCoord[1].xy + clamp(floor(gl_TexCoord[0].st * gl_TexCoord[1].zw),"
        "vec2(0.0), gl_TexCoord[1].zw - 1.0) + 0.5) / texsize)" :
        "texture2D(texunit0, (gl_TexCoord[1].xy + clamp(gl_TexCoord[0].st, 0.0, 1.0) * gl_TexCoord[1].zw) / texsize)";
    const char *at = strstr(src, sample);
    if (!at) return NULL;
    size_t prefix = (size_t)(at-src);
    char *out = malloc(strlen(src) + strlen(replacement) + 1);
    if (!out) return NULL;
    memcpy(out, src, prefix);
    strcpy(out + prefix, replacement);
    strcat(out + prefix, at + strlen(sample));
    return out;
}
#endif

/* Returns the shader source for name+ext as a malloc'd string (freed by the
 * caller): the game's own data/ file when present, otherwise the embedded
 * literal. *embedded is set to 1 when the literal was used. Atlas loads have no
 * embedded equivalent (their source is derived from the stock file), so an
 * atlas request with no file returns NULL.
 *
 * Port fix (PS Vita): the embedded vitaGL dialect is used unconditionally and
 * data/ is never opened. The game's data/{indexed,rgba}.{vert,frag} are GLSL
 * 1.20 written with gl_Vertex, gl_MultiTexCoordN and gl_TexCoord[N], none of
 * which vitaGL's translator handles, so preferring the file made every sprite
 * shader fail to compile ("Vita vertex shader compilation failed (GL error
 * 0x0)") and aborted start-up. src/shaders/vita/ is our rewrite, not Elecbyte
 * content, so there is no file to prefer -- see src/shaders/README.md. The
 * VPK used to substitute these four files into data/; that staging was removed
 * when the dialects were embedded, which is what exposed the file-first read.
 * Desktop keeps the game's file primary for fidelity validation. */
static char *Glr_ShaderText(const char *name, const char *ext, int atlas, int *embedded)
{
#ifndef MUGEN_VITA_GL
    char path[MAX_PATH];
    FILE *f;
#endif
    char *text;
    const char *literal;
    size_t len;

    *embedded = 0;
#ifndef MUGEN_VITA_GL
    Glr_ShaderPath(path, name, ext);
    f = Compat_Fopen(path, "rb");
    if (f != NULL) {
        return Gl_ReadFile(f);
    }
    if (atlas) {
        return NULL;
    }
#else
    (void)atlas;
#endif
    literal = Glr_EmbeddedShader(name, ext);
    if (literal == NULL) {
        return NULL;
    }
    len = strlen(literal);
    text = malloc(len + 1);
    if (text != NULL) {
        memcpy(text, literal, len + 1);
    }
    *embedded = 1;
    return text;
}

/* 0x0047C580: port fix: transactional read/compile/link, including cleanup. */
static int Glr_LoadShader(const char **defines, GlProgram *prog, const char *name, int atlas,
                          const SpriteShaderAsset *asset)
{
    char defs[GLR_DEFINES_SIZE];
    size_t n = 0;
    int wrote;
    GLint linked = 0;
    char *text, *src;
    int embedded = 0;
    GlProgram built = {0};
#ifdef MUGEN_VITA_GL
    int vita_palfx_disabled = 0;
#endif
    if (defines == NULL || prog == NULL || name == NULL) return 0;
#ifdef MUGEN_VITA_GL
    /* Port fix: default POSTPONED reports compile success before compilation.
     * Its linker can query a NULL GXM program after runtime/compiler failure.
     * We compile vertex then fragment as a pair and check each real result
     * before attaching either shader. Desktop compilation is unchanged. */
    vglSetSemanticBindingMode(VGL_MODE_SHADER_PAIR);
#endif
    defs[0] = '\0';
    for (; *defines != NULL; defines++) {
#ifdef MUGEN_VITA_GL
        if (strcmp(*defines,"PALFX_DISABLE")==0) vita_palfx_disabled = 1;
#endif
        wrote = snprintf(defs + n, sizeof(defs) - n, "#define %s\n", *defines);
        if (wrote < 0 || (size_t)wrote >= sizeof(defs) - n) return 0;
        n += (size_t)wrote;
    }
    wrote = snprintf(defs + n, sizeof(defs) - n, "#define PREMUL\n");
    if (wrote < 0 || (size_t)wrote >= sizeof(defs) - n) return 0;
    text = Glr_ShaderText(name, ".vert", atlas, &embedded);
    if (text == NULL) goto fail;
#ifndef MUGEN_VITA_GL
    if (atlas) {
        if (shader_fingerprint(text) != 0x6662101eu) { free(text); goto fail; }
        src = Gl_InsertDefines("#version 120\nvoid main(){ gl_TexCoord[0]=gl_MultiTexCoord0;"
                     "gl_TexCoord[1]=gl_MultiTexCoord1;"
                     "mat4 mv=mat4(gl_MultiTexCoord2,gl_MultiTexCoord3,gl_MultiTexCoord4,gl_MultiTexCoord5);"
                     "gl_Position=(gl_ProjectionMatrix*mv)*gl_Vertex; }\n", NULL);
    } else
#endif
        src = Gl_InsertDefines(text, defs);
    free(text);
    if (src == NULL) goto fail;
    built.vert = Glr_CompileShader(GLR_VERTEX_SHADER, src);
    if (built.vert == 0) goto fail;
    text = Glr_ShaderText(name, ".frag", atlas, &embedded);
    if (text == NULL) goto fail;
    /*
     * Two rewrites of the stock fragment source, and they are alternatives.
     * A ShaderSet asset supplies its own body, which samples the sprite itself
     * through the stock colour function; an atlas load replaces the texture
     * read with the rectangle-addressed one. An effect draw never takes the
     * atlas path -- Gl_DrawSprite clears `instanced` for it -- so they cannot
     * both apply, and the atlas rewrite additionally has to fingerprint the
     * stock text, which a rewritten body would no longer match.
     */
    if (asset != NULL) {
#ifdef MUGEN_VITA_GL
        const char *coord = "vTexCoord";
#else
        const char *coord = "gl_TexCoord[0]";
#endif
        char *fragment = SpriteShader_Fragment(text, asset, coord);
        free(text);
        text = fragment;
        if (!text) goto fail;
    }
#ifndef MUGEN_VITA_GL
    else if (atlas) {
        int indexed = strcmp(name, "indexed") == 0;
        if (shader_fingerprint(text) != (indexed ? 0x2642cb61u : 0xf82838a0u)) { free(text); goto fail; }
        char *adapted = atlas_fragment(text, indexed);
        free(text);
        text = adapted;
        if (!text) goto fail;
    }
#endif
    src = Gl_InsertDefines(text, defs); free(text);
    if (src == NULL) goto fail;
    built.frag = Glr_CompileShader(GLR_FRAGMENT_SHADER, src);
    if (built.frag == 0) goto fail;
    built.program = g_glewCreateProgram();
    if (built.program == 0) goto fail;
    g_glewAttachShader(built.program, built.vert);
    g_glewAttachShader(built.program, built.frag);
    g_glewLinkProgram(built.program);
    g_glewGetProgramiv(built.program, GL_LINK_STATUS, &linked);
#ifdef MUGEN_VITA_GL
    Glr_LogObject(built.program, 0);
#else
    Gl_LogInfo(built.program);
#endif
    if (!linked) goto fail;
#ifdef MUGEN_VITA_GL
    {
        GlrVitaProgram *cached = Glr_VitaProgram(built.program);
        if (cached->vertex.position < 0 || cached->vertex.texcoord < 0 || cached->vertex.matrix < 0) {
            Log_Printf("GL: %s is missing the Vita vertex interface\n", name);
            goto fail;
        }
    }
#endif
#define GLR_UNIFORM(field) built.field = g_glewGetUniformLocation(built.program, #field)
    GLR_UNIFORM(texunit0); GLR_UNIFORM(texunit1); GLR_UNIFORM(mask);
    GLR_UNIFORM(add); GLR_UNIFORM(invertall);
#ifdef MUGEN_VITA_GL
    /* Port fix: mul is a Cg built-in, so Vita shaders use an alias. */
    built.mul = g_glewGetUniformLocation(built.program, "uPalMul");
    if (!vita_palfx_disabled && built.mul < 0) {
        VitaDiag_Log("GAME SHADER REJECTED family=%s: active uPalMul missing\n",name);
        goto fail;
    }
#else
    GLR_UNIFORM(mul);
#endif
    GLR_UNIFORM(colorbal); GLR_UNIFORM(texsize); GLR_UNIFORM(src_alphamul);
#undef GLR_UNIFORM
#ifdef MUGEN_VITA_GL
    VitaDiag_Log("GAME SHADER READY family=%s program=%u mul_location=%i\n",name,built.program,built.mul);
#endif
    if (embedded) {
#ifdef MUGEN_VITA_GL
        VitaDiag_Log("GAME SHADER EMBEDDED family=%s\n", name);
        Log_Printf("GL: %s shader loaded from the embedded vitaGL dialect\n", name);
#else
        Log_Printf("GL: %s shader loaded from the embedded copy (data/ file absent)\n", name);
#endif
    }
    Glr_FreeProgram(prog);
    *prog = built;
    return 1;
fail:
#ifdef MUGEN_VITA_GL
    /* No data/ path: the Vita compiles the embedded dialect only, so naming a
     * file here would point at something this build never opened. */
    Log_Printf("GL: shader family %s failed (embedded vitaGL dialect)\n", name);
    VitaDiag_Log("GAME SHADER FAILED family=%s source=embedded-vita\n", name);
#endif
    Glr_FreeProgram(&built);
    return 0;
}

int Gl_LoadShader(const char **defines, GlProgram *prog, const char *name)
{
    return Glr_LoadShader(defines, prog, name, 0, NULL);
}

/*
 * 0x0047C990: loads the 9 variants of the "indexed" and "rgba" programs,
 * with the palette lookup mode of g_glIndexMode. Port fix: fail atomically
 * if any variant cannot compile or link.
 */
int Gl_LoadShaders(void)
{
    const char *mode = g_glIndexMode == 0 ? "INDEX_STANDARD" : (g_glIndexMode == 1 ? "INDEX_GEFORCE7" : "INDEX_SAFE");
    GlProgram indexed[GL_PROGRAM_COUNT] = {{0}}, rgba[GL_PROGRAM_COUNT] = {{0}};
    int i;
#ifdef MUGEN_VITA_GL
    /* Port fix: GL_INVALID_OPERATION hides the native module loader's error. */
    if (!VitaGl_InitShaderCompiler()) return 0;
#endif
    for (i = 0; i < GL_PROGRAM_COUNT; i++) {
        const char **defines = g_glShaderDefines[i];
        defines[0] = mode;
#ifdef MUGEN_PS5
        if (i >= PS5_STARTUP_SPRITE_VARIANTS) continue;
#endif
#ifdef MUGEN_VITA_GL
        Log_Printf("GL: loading Vita shader variant %i/%i\n", i + 1, GL_PROGRAM_COUNT);
        VitaDiag_Log("GAME VARIANT %i/%i\n",i+1,GL_PROGRAM_COUNT);
#endif
        if (!Gl_LoadShader(defines, &indexed[i], "indexed") || !Gl_LoadShader(defines, &rgba[i], "rgba")) {
            MatchLog_Printf(3, "Unable to load GL shader variant %i\n", i);
            goto fail;
        }
    }
    Gl_FreeShaders();
    memcpy(g_glProgramsIndexed, indexed, sizeof(indexed));
    memcpy(g_glProgramsRgba, rgba, sizeof(rgba));
#ifdef MUGEN_PS5
    Log_Printf("GL: linked %d PS5 2D programs at startup; perspective variants link on demand\n",
               2 * PS5_STARTUP_SPRITE_VARIANTS);
#endif
#ifndef MUGEN_VITA_GL
    const char *atlas_defs[] = {mode, "PERSPECTIVE_NONE", NULL};
    Glr_LoadShader(atlas_defs, &atlas_indexed, "indexed", 1, NULL);
    Glr_LoadShader(atlas_defs, &atlas_rgba, "rgba", 1, NULL);
#endif
#ifdef MUGEN_VITA_GL
    VitaDiag_Log("GAME SHADERS PASS %i/%i programs loaded by the real renderer\n",2*GL_PROGRAM_COUNT,2*GL_PROGRAM_COUNT);
#endif
    return 1;
fail:
    for (i = 0; i < GL_PROGRAM_COUNT; i++) {
        Glr_FreeProgram(&indexed[i]); Glr_FreeProgram(&rgba[i]);
    }
    return 0;
}

/* Deletes the GL objects of a program and clears it. */
static void Glr_FreeProgram(GlProgram *prog)
{
    if (prog->program != 0) {
#ifdef MUGEN_VITA_GL
        Glr_VitaForgetProgram(prog->program);
#endif
        if (g_glCurrentProgram == prog->program) {
            g_glewUseProgram(0);
            g_glCurrentProgram = 0;
        }
        g_glewDeleteProgram(prog->program);
    }
    if (prog->frag != 0) g_glewDeleteShader(prog->frag);
    if (prog->vert != 0) g_glewDeleteShader(prog->vert);
    memset(prog, 0, sizeof(*prog));
}

/* 0x0047CA50: deletes every program. */
int Gl_FreeShaders(void)
{
    int i;
    GlBatch_Flush();
#ifdef MUGEN_PS5
    memset(ps5_variant_attempted, 0, sizeof(ps5_variant_attempted));
#endif
#ifndef MUGEN_VITA_GL
    Glr_FreeProgram(&atlas_indexed);
    Glr_FreeProgram(&atlas_rgba);
#endif
    if (g_glCurrentProgram != 0) g_glewUseProgram(0);
    g_glCurrentProgram = 0;

    for (unsigned slot = 0; slot < sizeof(effect_programs) / sizeof(*effect_programs); ++slot)
        Glr_FreeProgram(&effect_programs[slot].program);
    memset(effect_programs, 0, sizeof(effect_programs));
    SpriteShader_FreeTextures();

    for (i = 0; i < GL_PROGRAM_COUNT; i++) {
        Glr_FreeProgram(&g_glProgramsIndexed[i]);
    }
    for (i = 0; i < GL_PROGRAM_COUNT; i++) {
        Glr_FreeProgram(&g_glProgramsRgba[i]);
    }
    return 1;
}

/* Reads a log using a known object class (Vita namespaces can overlap). */
static int Glr_LogObject(unsigned int obj, int is_shader)
{
    int size = 0;
    int len = 0;
    char *log;

    if (obj == 0) return 0;
    if (is_shader) {
        g_glewGetShaderiv(obj, GLR_INFO_LOG_LENGTH, &size);
    } else {
        g_glewGetProgramiv(obj, GLR_INFO_LOG_LENGTH, &size);
    }
    if (size <= 1) return 1;
    log = malloc((size_t)size);
    if (log == NULL) {
        return 0;
    }
    if (is_shader) {
        g_glewGetShaderInfoLog(obj, size, &len, log);
    } else {
        g_glewGetProgramInfoLog(obj, size, &len, log);
    }
    if (len > 0) {
        MatchLog_Printf(7, "%s\n", log);
#ifdef MUGEN_VITA_GL
        Log_Printf("GL: %s log: %s\n", is_shader ? "shader" : "program", log);
        VitaDiag_Log("GAME %s INFO %s\n",is_shader ? "SHADER" : "PROGRAM",log);
#endif
    }
    free(log);
    return 1;
}

/*
 * 0x0047CAF0: writes the info log of a shader or program to the match log.
 * Quirk: the original leaves the log size uninitialised (stack garbage) when
 * obj is neither a shader nor a program; here it is 0 then.
 */
int Gl_LogInfo(unsigned int obj)
{
    return Glr_LogObject(obj, obj != 0 && g_glewIsShader(obj));
}

/* 0x0047CBA0: the rest of f as a malloc'ed string; closes f. */
char *Gl_ReadFile(FILE *f)
{
    return ShaderSrc_ReadFile(f);
}
