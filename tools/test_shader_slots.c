/* ShaderSet sidecar cleanup through the production Explod removal/reset paths. */
#include "mugen.h"
#include "sprite_shader.h"

#include <assert.h>
#include <stdio.h>

static SpriteSet sprites;
static int freed;

#ifdef MUGEN_NO_SHADERSET
static int draws;
void Sprite_Draw(SpriteSet *set, int index, const DrawParams *dp)
{
    assert(set == &sprites && index == 3 && dp != NULL);
    assert(SpriteShader_DrawAsset() == NULL);
    ++draws;
}
#endif

int SpriteSet_Free(SpriteSet *set)
{
    assert(set == &sprites);
    ++freed;
    return 1;
}

int main(void)
{
    AnimState anim = {0};
    SysDrawItem item = {.anim = &anim};
    SysDrawList list = {.items = &item, .capacity = 1, .count = 1};
    SpriteShaderState effect = {.asset = 123, .time = -1};
#ifdef MUGEN_NO_SHADERSET
    const int enabled = 0;
    const DrawParams draw = {0};
#else
    const int enabled = 1;
#endif

    SpriteShader_SetEnabled(0);
    SpriteShader_Inherit(&item, &effect);
    assert(SpriteShader_Get(&item) == NULL);
    SpriteShader_SetEnabled(1);
    assert(SpriteShader_Get(&item) == NULL); /* Nothing was stored while off. */
#ifdef MUGEN_NO_SHADERSET
    SpriteShader_Draw(&sprites, 3, &draw, &effect);
    assert(draws == 1); /* A compiled-out effect must still draw the sprite. */
#endif

    SysDrawItem_Reset(&item);
    item.owner_id = 7;
    item.removeongethit = 1;
    item.sprites = &sprites;
    item.draw_sprites = &sprites;
    SpriteShader_Inherit(&item, &effect);
    assert((SpriteShader_Get(&item) != NULL) == enabled);

    Explods_RemoveOnHit(&list, 8);
    assert(list.count == 1 && item.used != 0 && freed == 0);
    assert((SpriteShader_Get(&item) != NULL) == enabled);

    Explods_RemoveOnHit(&list, 7);
    assert(list.count == 0 && item.used == 0 && freed == 1);
    assert(item.sprites == NULL && item.draw_sprites == NULL);
    assert(SpriteShader_Get(&item) == NULL);

    /* A stale sidecar at the recycled address cannot survive reset either. */
    SpriteShader_Inherit(&item, &effect);
    assert((SpriteShader_Get(&item) != NULL) == enabled);
    SysDrawItem_Reset(&item);
    assert(SpriteShader_Get(&item) == NULL);
    assert(item.anim == &anim);
    puts(enabled ? "ok: ShaderSet runtime opt-out and Explod slot cleanup"
                 : "ok: compiled-out ShaderSet falls back to the built-in drawer");
    return 0;
}
