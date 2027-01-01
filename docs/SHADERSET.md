# ShaderSet

ShaderSet runs a fragment shader on an individual 2D sprite draw: a
character, an Explod, a projectile, or a 2D stage element. It is an
addition to the engine, not part of the original M.U.G.E.N 1.1: a pack
that never uses it draws exactly as before.

Effects are GL-only. Set `[Video] RenderMode = OpenGL` (the default on
every port; Android and Vita overlays set it too). The software renderer
(`System`, and `OpenGLScreen`, which draws the software frames) ignores
the effect and draws the stock sprite.

| Renderer | Targets | ShaderSet |
| --- | --- | --- |
| Desktop OpenGL | `win32`, `win64`, `linux-x64` | Yes |
| OpenGL ES 3.0 | Android, `linux-arm64` (`MUGEN_GLES=1`) | Yes |
| VitaGL | PS Vita | Yes, with the restrictions below |
| System / OpenGLScreen | all | No, draws the stock sprite |

There is no global on/off key. An effect costs per sprite, so use it
where it is worth the draw call (see [Performance](#performance)).

## Quick start

1. Declare the shader in the character DEF. The path is relative to the
   DEF's directory.

   ```ini
   [Shaders]
   tint = shaders/tint.frag
   ```

2. Save the fragment next to the character's assets as
   `shaders/tint.frag`. The include line is required; the engine
   substitutes its sprite library for it.

   ```glsl
   #include "sprite_lib.frag.glsl"

   void main()
   {
       vec4 color = ikemenSpriteColor(ikemenSpriteUV());
       color.rgb *= vec3(param[0], 1.0, param[15]);
       FragColor = color;
   }
   ```

3. Activate it from a state. `name` selects the shader; every other
   field is optional.

   ```ini
   [State 200, Tint]
   type = ShaderSet
   trigger1 = Time = 0
   name = "tint"
   time = 20
   param0 = 0.4
   param15 = 0.7
   ```

4. Run the match and check `mugen.log` for a
   `ShaderSet: ... effect ready for shaders/tint.frag` line (`GL` or
   `GLES` depending on the renderer). If the shader does not compile,
   the log says so and the sprite is drawn with the stock shader.

The same controller exists in ZSS and uses the same fields:

```text
ShaderSet { name: "tint"; time: 20; param0: 0.4; param15: 0.7 }
```

## Concepts

- **Alias** — the name in a `[Shaders]` group (`tint` above). Aliases
  are matched case-insensitively and belong to the DEF that declared
  them: a character's aliases are in that character's DEF, a stage's in
  the stage DEF. Two characters can use the same alias independently.
- **Asset** — one alias plus the shader source it points to. Assets are
  read once, when the character or stage loads; edit the file and reload
  the match (or the stage) to pick up a change. Sources are limited to
  256 KiB. Two aliases with byte-identical source text share one
  compiled program.
- **Binding** — the effect currently attached to an object (a player, an
  Explod, a projectile, a stage element). It holds the asset, the 16
  parameters, the two optional textures, the remaining duration, and the
  pass flags. A binding only exists while an effect is active;
  `SpriteShader_Get` returning nothing means the stock sprite is drawn.
- **Pass** — a draw that is not the object's main sprite: its stage
  shadow, its reflection, or one of its afterimage frames. The three
  `shadow`/`reflection`/`afterimage` flags decide whether the effect is
  also used for those draws.

## Character setup

The `[Shaders]` group lives in the character's DEF (the file named by
`select.def`). Each line is `alias = relative/path.frag`; quotes around
either side are optional and surrounding whitespace is trimmed. Empty
or invalid lines are skipped. If an alias appears twice, the last line
wins. Read errors are logged once at load time
(`ShaderSet: could not read <path>`); the alias still exists and simply
cannot draw.

The source is read from that path inside the character's directory. If
the DEF itself came from an archive, the shader is looked up inside the
archive with the same relative path.

Aliases are available for the whole time the character is loaded —
including cached players — and are freed with the character.

The `shaders/` folder is only a convention; any relative path works. The
effect file is **not** embedded in the executable (unlike the stock
shaders), so it has to ship with the character or stage in every target's
data tree. Save it as plain ASCII/UTF-8 without a BOM: the engine appends
the file to the stock shader, so a BOM would be compiled as garbage.

Only the `sprite_lib.frag.glsl` line is substituted. GLSL has no include
search of its own in this build, so any other `#include` is passed to the
driver and fails.

## Limits

- One effect per object at a time. Applying another alias to the same
  player, Explod, projectile or stage element replaces the previous one.
- An effect covers the whole object, not an individual sprite or
  animation element.
- There is no global alias table: an alias belongs to a DEF. To borrow
  another character's shader, use `playerno`.
- Not supported for motif/system sprites, glTF models, video
  backgrounds, or the software renderer.
- No `#include` of your own files, no `#version`, and no shader stages
  other than the fragment.

## The ShaderSet controller

`type = ShaderSet` in a CNS state, or the `ShaderSet { ... }` block in
ZSS. It runs like any other controller (`trigger*` fields, `persistent`,
`ignorehitpause`), and in ZSS its fields are compiled in the script
frame, so locals are allowed.

| Field | Meaning | Default |
| --- | --- | --- |
| `name` | Alias to activate. An empty string clears the effect. Omit it to update the effect already on the target. | none |
| `time` | Duration in simulation ticks. `0` clears, a positive value counts down, any negative value lasts until cleared or the object resets. | `1` |
| `param0` … `param15` | Float expressions exposed to the shader as `param[0]` … `param[15]`. Only the ones named here are changed. | unchanged (0 on a new effect) |
| `tex1.spr`, `tex2.spr` | Optional SFF sprite, written as `group, image` (CNS expressions). | none |
| `tex1.anim`, `tex2.anim` | Optional AIR action number for an animated texture. Takes precedence over the sprite in that slot. | none |
| `shadow`, `reflection`, `afterimage` | Set to `0` to leave that pass unshaded. Each is an expression. | `1` |
| `redirectid` | Runtime player ID of the recipient. Unknown IDs make the controller do nothing. | the calling player |
| `playerno` | Shader aliases are taken from player slot 1–4 instead of the target's character. Out-of-range or empty slots do nothing. | the target's character |

A few consequences worth knowing:

- **`redirectid` and `playerno` choose different things.** `redirectid`
  picks which object gets the effect. `playerno` picks whose `[Shaders]`
  table the alias is looked up in. Parameters, the duration and the
  optional textures are evaluated in the *calling* object's expression
  context, and the textures come from the character that runs the
  controller (the caller's SFF and AIR), even when the alias comes from
  another slot.
- **Omitting `name` updates in place.** The current asset and elapsed
  time are kept, and only the parameters and texture slots you name are
  changed. The duration and pass flags are **not** sticky in this
  controller: `time` defaults to `1` and each of `shadow`/`reflection`/
  `afterimage` defaults to `1`, so an update that should preserve a long
  duration or a disabled pass has to repeat those fields. (The object
  forms below are different: there, an omitted duration keeps the
  object's remaining time and an omitted flag keeps its current value.)
- **Switching assets resets the binding.** A different alias clears the
  parameters and textures and restarts `sTime` at 0. The parameters named
  in that same controller call are then applied.
- **An unknown alias leaves the old effect alone.** The log says
  `ShaderSet: unknown shader <name>` and nothing is changed.
- **`time = 0` clears regardless of `name`.** So does `name = ""`.
- **The duration is counted by the object's own ticks.** A player's
  `time` does not advance while frozen in hitpause, and an effect on a
  helper follows the helper. `-1` (or any negative value) is the usual
  way to say "until something else clears it".
- **Custom-state owners are respected.** When the target is a helper
  running another character's states, the alias is looked up in the
  custom state owner's DEF unless `playerno` overrides it.

Example of a persistent effect that only animates parameters:

```ini
; Run once. Re-run it later with a new time or name to change the effect.
[State 1000, Activate]
type = ShaderSet
trigger1 = Time = 0
name = "heat"
time = -1
param0 = var(10) / 100.0

; Every tick: update only the parameter, the asset and timer stay.
[State 1001, Animate]
type = ShaderSet
trigger1 = 1
param0 = fvar(1)
```

> Compatibility: `SpriteShader_Parse` also accepts `shader` as a fallback
> for the alias, `shaderparam.pN` for `paramN`, and
> `shadertexN.spr|anim` for `texN.*`. These spellings are accepted
> everywhere the controller or object forms are parsed; prefer the plain
> fields in new content.

## Explod, ModifyExplod and Projectile

The object forms take the same settings behind a `shader.` prefix.
`Explod` and `Projectile` use them when the object is created;
`ModifyExplod` applies them to the matching existing object.

```ini
[State 300, Shaded Explod]
type = Explod
trigger1 = Time = 0
anim = 7000
shader.name = "dissolve"
shader.param0 = 0.35
shader.tex1.spr = 9000, 0
shader.time = 30
```

| Field | Meaning | Default |
| --- | --- | --- |
| `shader.name` | Alias to activate. Omit to update an effect the object already has. An empty value clears it. | none |
| `shader.param0` … `shader.param15` | Float expressions; only named entries change. | unchanged (0 on a new effect) |
| `shader.tex1.spr`, `shader.tex2.spr` | SFF sprite as `group, image`; resolved from the sprite set of the character that runs the controller. | none |
| `shader.tex1.anim`, `shader.tex2.anim` | AIR action; takes precedence over the sprite in that slot and steps with the object's ticks. | none |
| `shader.time` | Duration in ticks. `0` clears, positive counts down, negative persists. | the object's existing remaining time, else `-1` (its lifetime) |
| `shader.shadow`, `shader.reflection`, `shader.afterimage` | Pass flags; only the ones given change, so an update can turn one off without touching the others. | all on for a new effect |
| `shader.afterimage` interaction | A projectile's afterimage copies the effect from the frame that produced the trail sprite, so the trail keeps the parameters it was created with. | — |

`Projectile` applies the effect once at fire time. `ModifyExplod` with
only `shader.paramN` fields (no name) is the way to animate an existing
Explod's effect. With a `shader.name` it replaces the asset; with
`shader.time = 0` it removes the effect.

Compatibility spelling: the object forms also read `shader` (bare) for
the alias, `shaderparam.pN` and `shadertexN.*` for parameters and
textures, and `shadertime` for `shader.time`.

The auxiliary sprite and AIR action come from the character that owns
the controller (the Explod/projectile's owner), not from a `redirectid`
— those fields exist only on the ShaderSet controller.

## Shadows, reflections and afterimages

For a player, the effect normally covers the main sprite *and* the
draws that derive from it:

- **shadow** — the stage shadow / reflection pass drawn by
  `Player_DrawShadow`. A tint on the shadow may be unwanted; set
  `shadow = 0` (or `shader.shadow = 0`).
- **reflection** — the reflected copy of the player when the stage has a
  reflection. Same flag applies.
- **afterimage** — the trail frames of `AfterImage`/`AfterImageTime`.
  Each frame stores a copy of the effect state at the moment it was
  produced, so changing parameters later does not rewrite existing
  frames. Turning this flag off leaves the trail unshaded.

The flags are independent bits. Stage elements have no such passes, so
the flags are not read there.

## Stage setup

Declare stage aliases in the stage DEF's `[Shaders]` group. Paths are
relative to the stage DEF's directory.

```ini
[Shaders]
water = shaders/water.frag
```

A 2D `[BG ...]` element can carry a persistent effect. Stage values are
plain literals (they are read with the stage's `Ini_*` helpers, not the
CNS expression compiler).

```ini
[BG Water]
type = normal
spriteno = 5, 0
start = 0, 300
shader.name = water
shader.param0 = 0.25
shader.tex1.spr = 12, 0
```

| Field | Meaning |
| --- | --- |
| `shader.name` | Alias from this stage's `[Shaders]` group. Without it the element has no effect. |
| `shader.param0` … `shader.param15` | Literal floats, `0` when absent. |
| `shader.tex1.spr`, `shader.tex2.spr` | Sprite as `group, image`, from the stage's sprite set. |
| `shader.tex1.anim`, `shader.tex2.anim` | AIR action from the stage's animations; takes precedence over the sprite. |

`time`, `shadow`, `reflection` and `afterimage` are not read for stage
elements: a background effect lasts until the stage is unloaded or a
`BGCtrl` changes it.

A `[BGCtrl ...]` of `type = ShaderSet` applies an effect to elements for
its usual active window. It uses unprefixed fields and normal BGCtrl
timing and `ctrlid` rules.

```ini
[BGCtrlDef Tint]
ctrlid = 12

[BGCtrl Tint]
type = ShaderSet
time = 90, 120
name = water
param0 = 0.8
```

- The effect is applied while the controller's window is active and the
  element goes back to its `[BG ...]` shader when the window ends.
  `Bg_Reset` also restores the baseline at the start of a round.
- If several `ShaderSet` controllers match on the same tick, the last
  one wins; earlier matches do not restart its elapsed time or texture
  animations. The effect's `sTime` continues while the same alias stays
  active and restarts at 0 when the alias changes.
- **Omit `name` to clear the element's shader for the window.** This is
  the inverse of a `[BG]` declaration and is useful for turning an
  effect off for a section of a stage.
- A `BGCtrl` can only refer to aliases of its own stage DEF.

Effects are drawn for `normal` and `anim` elements, including tiled
ones, and for the GL path of `parallax` elements. Video backgrounds,
glTF stage models and the software renderer do not use them.

## Writing the fragment

### Include contract

Every effect source must contain this line, exactly:

```glsl
#include "sprite_lib.frag.glsl"
```

There is no such file on disk and none should be shipped: the engine
recognises the line and replaces it with the helper block below. Missing
the include rejects the asset with
`ShaderSet: <path> requires the portable sprite library include`.

The engine assembles the program from the normal stock sprite shader
(the embedded one, or the game's `data/{indexed,rgba}.frag` on desktop):

1. the stock `main()` is renamed to `mugenStockColor()`,
2. its `gl_FragColor` writes become `mugenSourceColor`,
3. its sprite texture coordinate reads become `mugenSourceUV`,
4. the helper block replaces the include line, and
5. the effect source is appended after the stock body.

That means the stock variant uniforms and functions are in scope, but
only the interface below is portable. Your shader must define
`main()` and write `FragColor`.

### Interface

The include defines:

| Name | Type | Meaning |
| --- | --- | --- |
| `FragColor` | lvalue | `gl_FragColor`. Write the final color here. |
| `COMPAT_TEXTURE(tex, uv)` | function | `texture2D`. Use it for any 2D texture sampling. |
| `param[0]` … `param[15]` | `float[16]` | The controller's `paramN` fields. |
| `iTime` | `float` | Game time in seconds (`g_game->frames / 60.0`). |
| `sTime` | `float` | Simulation ticks since the current effect was bound. |
| `iResolution` | `vec2` | Render target size in pixels (the window/framebuffer, not the 640×480 game coordinate space). |
| `aspectRatio` | `float` | `(iResolution.x * gameHeight) / (iResolution.y * gameWidth)`, for aspect correction. |
| `tex1`, `tex2` | `sampler2D` | The optional texture slots. The sampler itself, not clamped. |
| `ikemenSampleTex1(uv)`, `ikemenSampleTex2(uv)` | `vec4` | Sample a slot with the UV clamped to 0…1. For an indexed sprite the red channel holds the palette index as a normalized value. |
| `ikemenSpriteUV()` | `vec2` | The sprite's own texture coordinate, already perspective-corrected for the stock variant in use. |
| `ikemenSpriteColor(uv)` | `vec4` | Samples the sprite through the stock path: palette lookup, masking (including any `discard` the stock sprite shader performs), PalFX add/multiply/colorbalance/invert and source alpha. This is what makes a shader look like the sprite it replaces. |

Do not redeclare `tex1` or `tex2`; the include already declares both.

`bgl_RenderedTexture` is not part of the include. Declare it yourself to
read what has already been drawn to the current target:

```glsl
uniform sampler2D bgl_RenderedTexture;
```

The engine notices the declaration and binds a copy of the current
target to texture unit 4 for every draw that uses it. That copy is the
main cost of a framebuffer-reading shader. It is not available on
VitaGL: such a program is rejected and the sprite falls back to stock.

### Portable syntax

Write GLSL 1.20 / GLSL ES 1.00 that both accept:

- no `#version` line, no `sampler1D`, no `gl_TexCoord`, `gl_Vertex` or
  other desktop entry points;
- `varying`/`uniform`/`precision` as usual for a 1.00 fragment shader
  (the stock source already declares `precision mediump float;`);
- `COMPAT_TEXTURE` instead of `texture2D`/`texture`.

The stock examples in `src/shaders/{desktop,gles,vita}/` show the
dialects and the `////*EB_DEFINES*////` insertion contract; effect
sources do not use the marker because the stock body keeps it.

### Examples

Clear a sprite's green tint (uses only the portable interface):

```glsl
#include "sprite_lib.frag.glsl"

void main()
{
    vec4 color = ikemenSpriteColor(ikemenSpriteUV());
    color.g = min(color.g, max(color.r, color.b));
    FragColor = color;
}
```

A cosmetic glow driven by a parameter and `sTime`, blended with an
RGBA auxiliary sprite:

```glsl
#include "sprite_lib.frag.glsl"

void main()
{
    vec2 uv = ikemenSpriteUV();
    vec4 color = ikemenSpriteColor(uv);
    vec4 glow = ikemenSampleTex1(uv);
    float pulse = 0.5 + 0.5 * sin(sTime * 0.25);
    color.rgb = mix(color.rgb, glow.rgb, glow.a * param[0] * pulse);
    FragColor = color;
}
```

Both samples call `ikemenSpriteColor` first, so they keep the engine's
masking and PalFX behaviour. A shader that samples the stock texture
uniforms directly is tied to one renderer's internals.

For an indexed auxiliary sprite the texture contains palette indices,
not colors: the red channel carries the value (see
`ikemenSampleTex1`), so use an RGBA sprite when the slot is a color
overlay, or read `.r` when you want the index as a mask.

## Runtime semantics

- Effects are per object, not per animation. Every sprite the object's
  animation draws (including sub-elements queued by `Anim_DrawEffect`)
  gets the effect; a state change does not clear it.
- A player's effect is cleared by `Player_Reset` (start of round, helper
  creation reset) and by `Player_Free`. An Explod/projectile effect is
  cleared when the object is removed. A stage element's effect returns
  to its `[BG]` baseline on `Bg_Reset` and is freed with the stage.
- `SpriteShader_Tick` advances `sTime` and the auxiliary texture
  animations, and removes the effect when a positive `time` reaches 0.
  A player does not tick while hitpaused or suspended, so durations
  follow simulation ticks, not wall-clock time.
- Auxiliary animation textures step with the object. `texN.anim`
  overrides `texN.spr` in the same slot. A slot with no valid
  sprite/action binds no texture; the shader still runs.
- Because assets are read at character/stage load, a file that is fixed
  on disk is only picked up by reloading that character or stage.

## Performance

- **One draw per affected sprite.** An effect draw bypasses the GLES
  sprite atlas and the desktop atlas queue: an effect program samples
  the sprite through its own UVs and does not declare the atlas
  attributes (`a_instance_mvp`, `a_atlas_rect`, the seven texture/palette
  slots), so the renderer streams the standalone texture and submits the
  quad immediately. `SpriteAtlas`/`SpriteBatch` can stay on; they just
  do not merge these draws.
- **Program compilation is lazy and cached.** The first draw of an
  asset/variant compiles and links a program; that frame can hitch, and
  a compile or link failure falls back to the stock shader for that
  cache entry (an eviction can retry it). Desktop caches 32 programs
  (per asset *and* stock variant), GLES 32 (per asset and indexed/RGBA).
  The table is a FIFO, so a pack that cycles through more effects than
  slots recompiles instead of growing without bound.
- **Variants multiply programs.** On desktop an effect inherits the
  stock program's define set (index mode, perspective mode,
  `PALFX_DISABLE*`), so one asset can own several compiled variants.
  GLES compiles one program per indexed/RGBA sprite kind, and Vita uses
  the same desktop path (per variant and sprite kind) with its own
  parameter packing.
- **Framebuffer sampling copies the target per draw.** Only shaders that
  declare `bgl_RenderedTexture` pay for it.
- **Measure before optimizing a pack.** Compare the same scenario with
  the effect off (`name = ""`/`time = 0`) and on, keeping stage, seed,
  renderer and atlas/batching settings fixed. On a handheld, alternate
  the two runs several times; single-pair FPS comparisons on the
  RG351MP scatter by about ±4 fps.

## Diagnostics

All messages go to `mugen.log` (and the console log) through
`Log_Printf`. The useful ones:

| Message | Cause |
| --- | --- |
| `ShaderSet: could not read <path>` | `[Shaders]` path missing, unreadable, an empty file, or over 256 KiB. The alias exists but draws stock. |
| `ShaderSet: unknown shader <alias>` | The controller/object names an alias its DEF does not declare. The previous effect, if any, is untouched. |
| `ShaderSet: unknown background shader <alias>` | Same for a stage DEF. |
| `ShaderSet: <path> requires the portable sprite library include` | The source lacks `#include "sprite_lib.frag.glsl"`. |
| `ShaderSet: <path> cannot extend this renderer's sprite shader` | GLES could not splice the effect into the embedded stock source (the include is missing or the base source is unusable). |
| `ShaderSet: GL effect failed for <path>, using stock shader` | Desktop compile/link failure. Check the compiler's own log lines. |
| `ShaderSet: GLES effect failed for <path>, using stock shader` | Same for GLES. |
| `ShaderSet: framebuffer sampling is disabled on VitaGL` | The shader declares `bgl_RenderedTexture`; Vita falls back to stock. |
| `ShaderSet: GL effect ready for <path>` / `GLES effect ready for <path>` | The program compiled; the first draw will run it. |

The compiler's own info log is printed near the failure, and is usually
what names the offending line of GLSL.

## Testing a shader

1. Run a quick match with the effect active and check the log for the
   `effect ready` line and no `failed`/`requires` line.
2. Toggle the effect off (`name = ""` or `time = 0`) and confirm the
   sprite returns to stock. A shader that looks identical both ways is
   probably falling back silently.
3. Set a parameter to a value that must be visually obvious (for
   example make the shader use `param[0]` strongly, then set `param0` to
   `0` and to `1` in the controller) to prove the uniform path is
   connected, not just the shader being always-on.
4. Test an indexed sprite and an RGBA sprite; they use different stock
   variants.
5. For stage work, test the `[BG]` baseline, a `[BGCtrl]` window and the
   restore after it ends.
6. For a texture slot, test both `texN.spr` and `texN.anim`, and a
   missing sprite/action.

Port devices:

On an RG351MP, use the regular `port\arm64\build.bat` workflow and keep
its 640×480 configuration. Run the same match once with no active
ShaderSet and again with the effect. Keep renderer, stage, session seed
and atlas/batching settings fixed. Check the effect and the FPS overlay,
and compare drawn FPS and frame times. Repeat with sprite batching
enabled if it is part of the intended configuration.

For Vita, build with `port\psvita\build.bat --gl-selftest` and follow the
Vita port instructions for the runtime shader compiler. Check the tint
on indexed and RGBA sprites, then test a stage override and an auxiliary
texture on the device.

## Port integration notes

The feature was written against an older tree and merged back; four
things differ here and are worth knowing before changing this code
again.

- **The sprite atlas.** `src/gles_render.c` packs eligible indexed
  sprites into shared pages and addresses them through per-instance
  attributes (`a_instance_mvp`, `a_atlas_rect`, seven texture/palette
  slots). An effect program does not declare those, and it samples the
  sprite through its own UVs, so **an effect draw bypasses the atlas**:
  `gles_atlas_texture` is asked for the standalone texture, an SFF v3
  page sprite streams its own region, and the quad is submitted
  immediately instead of being queued. The desktop renderer skips its
  own atlas queue for the same reason (`Gl_DrawSprite` checks
  `g_spriteShaderDraw` before `Sff3_Texture`). The cost is one draw call
  per shader-affected sprite rather than a merged batch.
- **Shader source.** The stock bodies are the embedded literals in
  `src/shaders/` (desktop prefers the game's `data/` file first, for
  fidelity validation; GLES and Vita always use the embedded dialect).
  The asset is spliced in by `SpriteShader_Fragment`, which rewrites the
  stock body into a callable `mugenStockColor()` and leaves the
  `////*EB_DEFINES*////` marker in place so the variant defines are
  still inserted afterwards. On GLES the two base sources are **static
  literals** and must not be freed — only `SpriteShader_Fragment`'s
  result is owned.
- **Variant defines.** A desktop effect inherits `g_glShaderDefines[variant]`,
  so it gets the same index mode, perspective mode and `PALFX_DISABLE*`
  set as the stock program it replaces. GLES builds them with
  `gles_build_defines`.
- **Parameter delivery.** Desktop looks up each `param[i]` and uploads
  it individually; GLES uploads all 16 through `param[0]`; VitaGL has no
  `param[16]` array and takes four `vec4 mugenParamsN` instead. A shader
  that indexes `param` with a computed index works on desktop and GLES
  but not on Vita — use literal indices there. `VitaParameterAccess`
  rewrites literal `param[N]` in the source (outside comments) and
  rejects the shader if it finds a non-literal index.

### Device status

Verified on a Retroid Pocket Flip 2 (Adreno, GLES 3.0, Android 13): a
`ShaderSet` in `[Statedef -1]` tinting the character, on a 2D stage and
on a glTF 3D stage (`KOFXI_Esaka_1`), with the sprite atlas both off
(default) and on (`SpriteAtlas = 1`). `param0 = 0` renders identically
to no effect, so the uniform path is confirmed rather than the shader
merely being always-on. VitaGL remains unverified.
