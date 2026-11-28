/* ShaderSet sidecar cleanup through the production Explod removal/reset paths. */
#include "mugen.h"
#include "sprite_shader.h"

#include <assert.h>
#include <stdio.h>

static SpriteSet sprites;
static int freed;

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

    SysDrawItem_Reset(&item);
    item.owner_id = 7;
    item.removeongethit = 1;
    item.sprites = &sprites;
    item.draw_sprites = &sprites;
    SpriteShader_Inherit(&item, &effect);
    assert(SpriteShader_Get(&item) != NULL);

    Explods_RemoveOnHit(&list, 8);
    assert(list.count == 1 && item.used != 0 && freed == 0);
    assert(SpriteShader_Get(&item) != NULL);

    Explods_RemoveOnHit(&list, 7);
    assert(list.count == 0 && item.used == 0 && freed == 1);
    assert(item.sprites == NULL && item.draw_sprites == NULL);
    assert(SpriteShader_Get(&item) == NULL);

    /* A stale sidecar at the recycled address cannot survive reset either. */
    SpriteShader_Inherit(&item, &effect);
    assert(SpriteShader_Get(&item) != NULL);
    SysDrawItem_Reset(&item);
    assert(SpriteShader_Get(&item) == NULL);
    assert(item.anim == &anim);
    puts("ok: Explod removal and slot reuse clear ShaderSet bindings");
    return 0;
}
