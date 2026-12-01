# ShaderSet

ShaderSet applies a fragment shader to an individual 2D sprite draw. Set
`[Video] RenderMode = OpenGL` to use it with desktop OpenGL, OpenGL ES, or
VitaGL. It uses the configured game resolution, including 640×480 on the
RG351MP. System mode draws the original sprite.

| Renderer | Effect draws | Status |
| --- | --- | --- |
| Desktop OpenGL (`win32`, `win64`, `linux-x64`) | Yes | All 16 `param` floats and both texture slots |
| OpenGL ES 3.0 (Android, `linux-arm64`) | Yes | Device-verified, see "Device status" |
| VitaGL (PS Vita) | Yes | Unverified; no computed `param` index, and `bgl_RenderedTexture` falls back to stock |
| System (software) | No | Draws the original sprite |

To turn off custom effects without rebuilding, set `ShaderSet = 0` under
`[Video]` in `data/mugen.cfg` and restart. It defaults to `1`. To omit the
feature from a build, use `--no-shaderset`. Either way, packs can still use
ShaderSet syntax: the engine logs that custom effects are disabled when it
encounters them and draws with the built-in shaders instead.

## Character setup

Add the shader alias and relative path to the character DEF.

```ini
[Shaders]
tint = shaders/tint.frag
```

Save this as `shaders/tint.frag` alongside the character's assets.

```glsl
#include "sprite_lib.frag.glsl"

void main()
{
    vec4 color = ikemenSpriteColor(ikemenSpriteUV());
    color.rgb *= vec3(param[0], 1.0, param[15]);
    FragColor = color;
}
```

Activate the effect from a CNS state.

```ini
[State 200, Tint]
type = ShaderSet
trigger1 = Time = 0
name = "tint"
time = 20
param0 = 0.4
param15 = 0.7
```

The same controller is available in ZSS.

```text
ShaderSet { name: "tint"; time: 20; param0: 0.4; param15: 0.7 }
```

| Field | Behavior |
| --- | --- |
| `name` | Shader alias. Omit it to update the active shader. Use an empty name to clear the effect. |
| `time` | Duration in simulation ticks, including the tick when the effect is applied. Defaults to one tick. Use `0` to clear or `-1` to keep the effect until it is cleared or the object resets. |
| `param0` through `param15` | Float expressions exposed as `param[0]` through `param[15]`. Use literal indices for VitaGL. |
| `tex1.spr`, `tex2.spr` | Optional SFF sprite, specified as group and image numbers. |
| `tex1.anim`, `tex2.anim` | Optional AIR action number for an animated texture. Takes precedence over the sprite in that slot. |
| `redirectid` | Runtime player ID of the effect recipient. |
| `playerno` | Select the shader aliases of a numbered player slot from 1 through 4. |
| `shadow`, `reflection`, `afterimage` | Set a flag to `0` to disable that pass. Each defaults to `1`. |

Use the `shader.` prefix on `Explod`, `ModifyExplod`, and the CNS
`Projectile` controller. For example, set `shader.name = "tint"` and
`shader.param0 = 0.4` on an Explod. A newly configured object effect defaults
to the object's lifetime. Afterimages retain the shader parameters from the
frame that produced the trail sprite.

## Stage setup

Declare aliases in the stage DEF's `[Shaders]` section, exactly as a character
does. They are loaded into the background by `Bg_Load`, so a shader a stage
declares can only be used by that stage's own elements and controllers.

```ini
[Shaders]
tint = shaders/tint.frag
pulse = shaders/pulse.frag
```

### Stage elements

A 2D `[BG ...]` element wears a shader for as long as the background is
loaded, by putting the `shader.` prefix on the element's own fields.

```ini
[BG 0]
type = normal
spriteno = 0,0
id = 12
shader.name = tint
shader.param0 = 0.4
shader.param15 = 0.7
```

| Field | Behavior |
| --- | --- |
| `shader.name` | Shader alias, as declared in this stage's `[Shaders]`. Required for any of the other fields to apply. An unknown alias logs `ShaderSet: unknown background shader` and the element draws with the stock shader. |
| `shader.param0` through `shader.param15` | Float **literals** exposed as `param[0]` through `param[15]`. Unlike the character controller these are not expressions -- there is no player context to evaluate one against. |
| `shader.tex1.spr`, `shader.tex2.spr` | Optional sprite from the stage's own SFF, as group and image numbers. |
| `shader.tex1.anim`, `shader.tex2.anim` | Optional AIR action number for an animated texture. Takes precedence over the sprite in that slot, and ignores `shader.texN.spr` if the action does not exist. |

An element's shader never expires: it is the baseline that a `[BGCtrl ...]`
override returns to, and `Bg_Reset` restores it. Omitting `shader.name` skips
the whole block, so parameters without a name have no effect.

Every effect draw is one draw call per sprite, so the type of the element
matters:

| Element `type` | Effect drawn | Note |
| --- | --- | --- |
| `normal` | Yes | Untiled draws once; a tiled element draws once per tile, not once for the whole surface |
| `anim` | Yes | Both untiled and tiled |
| `parallax` | OpenGL renderer only | The software parallax path draws row by row and ignores the effect |
| `shader` | Yes | The whole screen, from no sprite at all; see below |
| `video` | No | Decoded straight to the target |
| `dummy`, `h*` | No | Never drawn |

An element that is hidden does not draw at all, so a `visible = 0` or
`enable = 0` `[BGCtrl ...]` also hides its shader.

### Full-screen shader elements

`type = shader` is an element that is nothing but its effect: it is drawn
across the whole render target and needs no sprite, so `spriteno`,
`actionno` and even the stage's `[BGdef] spr` are optional for it. A stage
whose elements are all shaders needs no sprite file.

```ini
[Shaders]
fullbg = shaders/fullbg.frag

[BGdef]

[BG Sky]
type  = shader
name  = fullbg
layerno = 0
```

The stage still needs its `[BGdef]` group, even empty: `Bg_Load` requires it, and
it is where `spr` and `bgclearcolor` would go. Only the `spr` key is optional
here -- with no sprite element in the background there is nothing to load from
an SFF.

| Field | Behavior |
| --- | --- |
| `name` | Shader alias from this stage's `[Shaders]`. Required: an element with no name fails the load (`Missing name for shader element`) instead of drawing nothing. `shader.name` is accepted too. |
| `param0` .. `param15` | Float **literals**, exposed as `param[0]` .. `param[15]`. They are unprefixed here, because there is no sprite for the `shader.` prefix to distinguish them from -- `shader.paramN` is **not** read for this element type. |
| `tex1.spr`, `tex2.spr`, `tex1.anim`, `tex2.anim` | Optional, from the stage's own SFF, unprefixed like the parameters. |
| `layerno`, `trans`, `alpha` | Applied normally, so an additive or alpha background effect blends like any other element. `alpha` scales the effect's own output, whether or not it samples the sprite (see "Full-screen alpha" below). |
| `start`, `delta`, `scalestart`, `tile` | Ignored: the quad is the render target, not a placement. |

The effect places its own content, so leave it to `gl_FragCoord` or
`iResolution` rather than to sprite UVs (`ikemenSpriteUV()` still exists but
its quad is the whole screen). `[BGCtrl ...]` with `type = ShaderSet`
overrides it exactly as it overrides any other element's `shader.name`.

Under the hood the effect is submitted as a shared 1x1 white carrier sprite
stretched over the target (`Bg_ShaderCarrier` in `src/bg.c`); the embedded
fragment body replaces the stock one and never samples it, so no texture is
uploaded per element. System mode draws nothing for a shader element and says
so once in `mugen.log`, because the software renderer has no effect path --
unlike a sprite element there is no original sprite to fall back to.

For the same reason an effect that cannot be used draws **nothing** rather than
the stock sprite: a failed compile or link, `[Video] ShaderSet = 0`, a build
made with `--no-shaderset`, and an alias the stage does not declare all skip
the draw. The white carrier under the stock program would cover the whole fight.
Ordinary sprite elements keep their stock fallback.

#### Full-screen alpha

`alpha` on a `type = shader` element scales whatever the effect writes, not just
the colour of a sampled sprite: the generated fragment calls the effect's
`main()` and then multiplies its output, by `alpha_src` premultiplied (desktop
GL and VitaGL) or into the alpha channel (GLES). So

```glsl
void main() { FragColor = vec4(1.0, 0.0, 0.0, 1.0); }
```

with `trans = addalpha` and `alpha = 64,64` contributes a quarter-strength red,
not full-strength red. A sprite effect is unaffected: its colour already carries
the alpha through `ikemenSpriteColor()`, so the multiplier is 1 there.

A parallax element is the one case the draw path decides: an OpenGL renderer
draws it as a sheared quad through `SpriteShader_Draw` and takes the effect,
while the software path stretches it row by row, has no per-draw hook, and
ignores the effect rather than falling back to the stock sprite.

### Stage controller overrides

A `[BGCtrl ...]` with `type = ShaderSet` applies a shader for a window of
stage time. It uses unprefixed fields and the existing controller timing and
`ctrlid` rules, and the element resumes its configured shader when the
override ends.

```ini
[BGCtrlDef Example]
ctrlid = 12

[BGCtrl Tint]
type = ShaderSet
time = 90, 120
name = pulse
param0 = 0.8
```

The element and the controller are the two halves of one feature: the element
field is the shader the element always wears, and the controller is a timed
override of it. They compose, so a stage normally carries both.

| | `[BG ...]` element | `[BGCtrl ...]` |
| --- | --- | --- |
| Field prefix | `shader.` | none |
| Active | Always, for the life of the background | Only while its `time` window is open |
| When it ends | n/a | The element returns to its own `shader.*` baseline, or draws unshaded if it had none |
| Reach | That one element | Every element matching `ctrlid` |
| Cost | None per tick | One lookup and a pointer compare per element per tick |
| Reset | Restored by the background reset | Its timer restarts, so the window replays from the top of the stage |

Prefer the element for a look that is part of what the element is, and the
controller for anything on the stage clock -- a tint that arrives at a cue, a
pulse on a `[BGCtrlDef]` `looptime` cycle, or one shader shared by several
elements instead of repeating `shader.*` on each.

Details that decide how a stage behaves:

- The window is the ordinary controller window: `time = start,end` fires on
  every tick in it, a single value fires once, an absent `time` fires on tick
  0 only, and `time = -1` fires once on the very first tick. The timer counts
  every tick and wraps at `looptime`, so **a `looptime` shorter than `start`
  means the window is never reached** -- the usual reason a timed effect never
  appears.
- An element cannot carry parameters without a `shader.name`; the baseline is
  skipped when the name is missing. A controller without a `name` is legal and
  acts as a clear for its window.
- A window that stays open across ticks does not restart the effect. `sTime`
  and any `shader.texN.anim` run continuously through `time = 0,120` rather
  than being reset each tick. When more than one controller matches in the same
  tick, the last one in file order wins.
- Scope a controller with `ctrlid`. An omitted `ctrlid` means every element,
  and elements without an `id` are all id `0` -- the expensive case, because
  each affected sprite is a separate draw call.
- `type = ShaderSet` is a port addition, registered as type 21. That is below
  the engine's `BGCTRL_TYPE_LIMIT` of 100, so it runs under the same rules as
  every original controller type.

## Fragment interface

| Input | Meaning |
| --- | --- |
| `ikemenSpriteUV()` | Sprite-local texture coordinates. |
| `ikemenSpriteColor(uv)` | Engine sprite sampling with the current palette, masking, color effects and alpha. Use this when changing sprite color. |
| `ikemenSampleTex1(uv)`, `ikemenSampleTex2(uv)` | Samples the optional texture slots. Indexed sprite textures expose their indices in the red channel as normalized values. |
| `iTime`, `sTime` | Game time in seconds at 60 ticks per second, and elapsed simulation ticks for the current effect. |
| `iResolution`, `aspectRatio` | Current render target dimensions and the aspect correction relative to the game's logical coordinate space. |
| `COMPAT_TEXTURE` | Portable alias for sampling a 2D texture. |
| `bgl_RenderedTexture` | Declare this optional `sampler2D` to read pixels already drawn to the current target. On VitaGL such a shader falls back to stock rendering. |

Use the portable include and the syntax accepted by GLSL 1.20 and GLSL ES
1.00. A missing file or shader compilation/link error falls back to the stock
sprite shader, except for a `type = shader` element, which has no sprite to fall
back to and draws nothing (see "Full-screen shader elements"). Check
`mugen.log` for `ShaderSet:` diagnostics. A first draw can compile a new shader
variant. Failed variants stay on the fallback until that cache entry is evicted
or the renderer resets. Framebuffer sampling also copies the render target for
each draw that uses it.

## Handheld verification

On an RG351MP, use the regular `port\arm64\build.bat` workflow and keep its
640×480 configuration. Run the same match once with no active ShaderSet and
again with the effect. Keep renderer, stage, session seed, and atlas/batching
settings fixed. Check the effect and the FPS overlay, and compare drawn FPS
and frame times. Repeat with sprite batching enabled if it is part of the
intended configuration.

For Vita, build with `port\psvita\build.bat --gl-selftest` and follow the Vita
port instructions for the runtime shader compiler. Check the tint on indexed
and RGBA sprites, then test a stage override and an auxiliary texture on the
device.

## Port integration notes

The feature was written against an older tree and merged back; four things
differ here and are worth knowing before changing this code again.

- **The sprite atlas.** `src/sdl2`'s GLES renderer packs eligible indexed
  sprites into shared pages and addresses them through the per-instance
  attributes (`a_instance_mvp`, `a_atlas_rect`, seven texture/palette slots).
  An effect program does not declare those, and it samples the sprite through
  its own UVs, so **an effect draw bypasses the atlas**: `gles_atlas_texture` is
  asked for the standalone texture, an SFF v3 page sprite streams its own
  region, and the quad is submitted immediately instead of being queued. The
  desktop renderer skips its own atlas queue for the same reason
  (`Gl_DrawSprite` checks `g_spriteShaderDraw` before `Sff3_Texture`). The cost
  is one draw call per shader-affected sprite rather than a merged batch.
- **Shader source.** The stock bodies are the embedded literals in
  `src/shaders/` (desktop prefers the game's `data/` file first, for fidelity
  validation; GLES and Vita always use the embedded dialect). The asset is
  spliced in by `SpriteShader_Fragment`, which rewrites the stock body into a
  callable `mugenStockColor()` and leaves the `////*EB_DEFINES*////` marker in
  place so the variant defines are still inserted afterwards. On GLES the two
  base sources are **static literals** and must not be freed -- only
  `SpriteShader_Fragment`'s result is owned.
- **Variant defines.** A desktop effect inherits `g_glShaderDefines[variant]`,
  so it gets the same index mode, perspective mode and `PALFX_DISABLE*` set as
  the stock program it replaces. GLES builds them with `gles_build_defines`.
- **Parameter delivery.** Desktop and GLES fetch `param[0]` and `glUniform1fv`
  all 16; VitaGL has no `param[16]` array and takes four `vec4 mugenParamsN`
  instead. A shader that indexes `param` with a computed index works on desktop
  and GLES but not on Vita -- use literal indices there.

### Device status

Verified on a Retroid Pocket Flip 2 (Adreno, GLES 3.0, Android 13): a
`ShaderSet` in `[Statedef -1]` tinting the character, on a 2D stage and on a
glTF 3D stage (`KOFXI_Esaka_1`), with the sprite atlas both off (default) and
on (`SpriteAtlas = 1`). `param0 = 0` renders identically to no effect, so the
uniform path is confirmed rather than the shader merely being always-on. VitaGL
remains unverified.

## Where the stage path lives

The stage side is split across three modules; a change to one usually needs a
matching change in the others.

| Step | Code |
| --- | --- |
| Aliases from `[Shaders]` | `SpriteShader_Load`, called from `Bg_Load` (`src/bg.c`) |
| Element baseline (`shader.*`) | `SpriteShader_ReadStage(e, bg, ini, "shader.", 1)`, `src/bg.c` |
| Controller rule (unprefixed) | `SpriteShader_ReadStage(c, bg, ini, "", 0)`, `src/bg.c` `BgCtrl_Load` |
| Controller fires | `SpriteShader_StageOverride`, from `BgCtrl_Run` |
| Rule adopted / effect ticked | `SpriteShader_StageTick`, from `Bg_Tick` |
| Baseline restored | `SpriteShader_StageReset`, from both `Bg_Reset` and the override ending |
| Binding freed | `SpriteShader_Clear`, from `Bg_Free` |
| Draw | the `SpriteShader_Draw(...)` calls in `BgElem_Draw*`, and
`SpriteShader_DrawFullScreen` for a `type = shader` element |

The per-object binding is a hash table keyed by the object address, so the
element and controller pointers are stable for as long as the background is
loaded. `Bg_Reset` resets the controller timer, which is what makes a windowed
effect replay when the stage restarts.

## Build and test coverage

`MUGEN_SHADERSET` defaults to `1` in `src/mugen.h`. Setting it to `0` compiles
the whole feature out -- the `#else` half of `src/sprite_shader.c` keeps every
entry point as an empty function that draws the stock sprite -- so a stage
using the syntax still loads and runs. Turn it off with `make
MUGEN_SHADERSET=0` (`build.sh --no-shaderset`), `-DMUGEN_SHADERSET=OFF` for the
CMake ports, `-PmugenShaderSet=OFF` for a direct Android Gradle build, or
`port\psvita\build.bat`/`port\arm64\build.bat`/`port\android\build.bat
--no-shaderset`. `[Video] ShaderSet = 0` is the runtime switch and does the
same without a rebuild (`src/config.c`).

`tools/test_shader_slots.sh` runs in CI (`.github/workflows/build.yml`) and
covers the compiled-out fallback and Explod slot cleanup. It does **not** cover
the `[BG ...]` / `[BGCtrl ...]` windows or parameter delivery -- those rely on
the handheld verification above, so check both when touching the stage path.
