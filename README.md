# mugen-unleashed

A C reconstruction of M.U.G.E.N 1.1 Beta 1, with portable SDL2 backends and
optional upstream glTF stages. Engine behavior and original address/layout
comments remain the reference; platform fixes are documented in source.

**SDL2 is the only supported SDL version.** Root MSVC/CMake support has been
retired. Android and PS Vita retain their own CMake projects.

## Build

See the [build guide](docs/BUILDING.md) for prerequisites, platform options,
output paths and verification. Run these from the repository root:

| Target | Command Prompt or shell | PowerShell |
|---|---|---|
| [Windows](docs/BUILDING.md#windows) | `build.bat /build32` | `.\build.ps1 -Build32` |
| [Native Linux](docs/BUILDING.md#native-linux) | `./build.sh` | `pwsh -File ./build.ps1` |
| [Linux ARM64 cross-build](docs/BUILDING.md#linux-arm64-cross-build) | `port\arm64\build.bat` | `.\port\arm64\build.ps1` |
| [Android](docs/BUILDING.md#android) | `port\android\build.bat` | `.\port\android\build.ps1` |
| [PS Vita](docs/BUILDING.md#ps-vita) | `port\psvita\build.bat` | `.\port\psvita\build.ps1` |

On Linux, `make MUGEN_ROLLBACK=1` enables experimental 1v1 GGPO rollback
netplay. See [rollback setup and testing](docs/ROLLBACK.md).

## Game data and settings

The engine requires a compatible game tree in `install/`; existing assets and
`mugen.cfg` settings are retained. `data/mugen.cfg` and the platform overlay are
embedded in the binary and written only when the tree lacks them, so no config
has to be copied in by hand. `tools/fetch_game_data.sh` can populate an empty
installation. Keyboard/gamepad binding numbers and resolution settings are
unchanged by the SDL2-only transition.

## Character scripting

- [CNS scripting](docs/CNS_SCRIPTING.md): character files, commands, triggers,
  controllers, and a complete move example for M.U.G.E.N-compatible characters.
- [ZSS scripting](docs/ZSS_SCRIPTING.md): structured states, functions, numeric
  maps, and the subset of Ikemen GO features this engine supports.
- [ShaderSet](docs/SHADERSET.md): per-sprite shaders for characters and stages.

## Validation and migration record

[SDL2_ONLY_PLAN.md](docs/SDL2_ONLY_PLAN.md) records the implementation order,
acceptance criteria, validation results and remaining hardware checks. The old
SDL1-capable build remains retrievable at commit `6753f6b`; active builds and
tests do not require its libraries or headers.

```sh
python3 tools/check_sdl2_only.py
sh tools/test_zoomdiff.sh
sh tools/test_render_baseline.sh
sh tools/test_sdl2helpers.sh
sh tools/test_sdl2input.sh
SDL_AUDIODRIVER=dummy sh tools/test_sdl2audio.sh
```

The scaler/render suites compare against committed synthetic baseline hashes.
They never regenerate expected values from the candidate implementation.
Other rendering, config, gamepad and platform tests remain under `tools/` and
the platform test directories. Missing runtime capabilities report SKIP.

## 3D stages

See [Using 3D stages](docs/3D_STAGES.md) to install a stage, set up its camera and model, or troubleshoot a blank background.

The merged upstream code adds 3D stages to the engine, compatible with the ones made for
[Ikemen GO](https://github.com/ikemen-engine/Ikemen-GO). This is new code, not part of the
original. A stage gets a glTF 2.0 model (`.glb` or `.gltf`) through its `.def`:

```ini
[Camera]
fov = 30                 ; vertical field of view in degrees (default 40)

[BGdef]
model = mystage.glb      ; relative to the stage's directory
spr = mystage.sff        ; still used for the stage portrait

[Model]
offset = 0, -0.16, -0.7  ; x, y, z of the model in the view; z is the depth of the ground
scale = 0.0575, 0.0575, 0.0575
```

As in Ikemen GO:

- the `[Model] offset` y moves the stage's `zoffset` onto the ground of the model;
- a stage with a model needs no `[BG]` element;
- `[Camera] near`, `far` and `yshift` are read as well.

The model follows the camera. It is drawn under the `[BG]` elements of the back layer. Nodes
with a `layerNumber` extra of 1 are drawn in front of the players, together with the model's
second scene.

What the desktop OpenGL profile supports:

- node hierarchies;
- base colour textures (PNG, JPEG and uncompressed RGBA DDS, the formats Ikemen GO reads) and
  vertex colours;
- `alphaMode` and `doubleSided`;
- `KHR_texture_transform`;
- node animations (linear, step and cubic spline), skins and morph targets (with weight
  animations);
- `KHR_animation_pointer` on the targets Ikemen GO animates: node transforms and weights, mesh
  weights, material factors, alpha cutoff, occlusion strength and texture transforms, light
  colour, intensity, range and cone angles;
- punctual lights (`KHR_lights_punctual`: directional, point and spot, up to 4 per scene);
- PBR materials (metallic-roughness, normal, occlusion and emission maps,
  `KHR_materials_unlit`);
- environment maps (image based lighting) from an equirectangular Radiance HDR panorama:
  `[Model] environment = sky.hdr` and `environmentintensity` (1);
- shadow maps, with the light and node extras `shadowMapNear`, `shadowMapFar`,
  `shadowMapLeft`, `shadowMapRight`, `shadowMapBottom`, `shadowMapTop` and `shadowMapBias`.
  `[Video] EnableModelShadow = 0` in `mugen.cfg` turns them off;
- the Ikemen GO node extras `trans`, `disableZTest`, `disableZWrite`, `castShadow`,
  `layerNumber`, `id` and `meshOutline` (with the `_OUTLINE_ATTRIBUTE` vertex attribute);
- the animation extras `id`, `loopCount` and `enabled`;
- `[BGCtrl3D]` groups of type `Anim` and `Visible`, aimed at the `id` extras of animations and
  nodes by `ctrlid`, on Ikemen GO's timing.

A model without lights or an environment map is drawn unlit, as Ikemen GO does. Like Ikemen GO,
the engine ignores a second set of joints (`JOINTS_1` / `WEIGHTS_1`). 3D stages need
the OpenGL renderer. Shadows need float textures (OpenGL 3.0 or `ARB_texture_rg` /
`ARB_texture_float`), environment maps OpenGL 3.0. Problems with models are written to
`mugen.log`.

Screens and storyboards can have a 3D background too, as in Ikemen GO. The motif (`[Files] model`)
or the storyboard (`[SceneDef] model`) names the model. Each background group then picks a scene of
it and places a fixed camera:

```ini
[TitleBGdef]
scenenumber = 0          ; the glTF scene to draw (none without)
fov = 40
near = 0.1
far = 1000
modeloffset = 0, -1.5, -8
modelrotate = 10, 20, 0  ; degrees
modelscale = 0.015, 0.015, 0.015
```

The code is in `src/model.c` (glTF models), `src/stage3d.c` (stages) and `src/bg3d.c` (screen and
storyboard backgrounds). Where the original code calls into it, a `mugen-unleashed:` comment marks
the change.


Desktop Makefile builds enable this with `MUGEN_MODEL3D=1` (default when
`MUGEN_GLES=0`); `MUGEN_MODEL3D=0` disables it. This renderer uses desktop GLSL 1.20, with
GLSL 1.30/OpenGL 3.0 for environment maps. GLES 3.0 and Vita have separate model
profiles with fewer features; see the [platform support table](docs/3D_STAGES.md#platform-support)
for build options and limitations.

See `docs/UPSTREAM_MERGE.md` for the exact upstream revision, compatibility
choices and remaining qualification limits.

## Asset tools

The [asset tools guide](docs/ASSET_TOOLS.md) explains how to convert SND banks
with `sndcli`, inspect or repack sprites with `sffcli`, and check a game pack's
file paths with `validate`.

## Sprite atlases, LZ4 and mixed sound banks

These are mugen-unleashed additions, not part of the original engine.

### SFF 3.00 atlases

`src/sffatlas.c` adds an SFF 3.00 archive that stores sprites as rectangles
borrowed from shared pages instead of one record per image. Use
[`sffcli --atlas`](docs/ASSET_TOOLS.md#sffcli--inspect-export-or-convert-sprites)
to convert an archive.

The sibling is preferred automatically: a DEF naming `kfm.sff` will use
`atlas.kfm.sff` when it exists and is valid, and fall back to the original if it
is not. An explicit filename beginning with `atlas.` is opened exactly as named.
This keeps atlasing opt-in per asset — only assets that ship an
`atlas.<name>.sff` are atlas-backed. The wire format, conversion rules and
rendering behaviour are in [docs/SFFv3.md](docs/SFFv3.md).

The GLES renderer draws eligible consecutive sprites with instancing, sharing a
draw when shader, clipping, masking and blend agree. Each distinct
sprite/palette texture pair takes one of seven slots; the eighth starts a new
draw. `MUGEN_SPRITEBATCH=0` forces one draw per sprite for comparison.

### LZ4 sprite format 13

`third_party/lz4` is LZ4 1.10.0. Sprite format 13 adds it as a codec alongside
the original RLE8/RLE5/LZ5/PNG formats: lossless at any bit depth, decoded with a
single allocation-free call. `sffcli --optimize --format lz4` (the default) uses
it. The tool keeps a sprite raw if the codec cannot beat its decoded size;
the resulting archive can still be larger than the input.

### Mixed WAV/Ogg sound banks

Sound banks may mix WAV and Ogg entries. An entry whose data begins with `OggS`
is routed to the resampled Ogg decoder on both the eager and lazy (sound cache)
paths; everything else goes through the WAV decoder. Use
[`sndcli`](docs/ASSET_TOOLS.md#sndcli--compress-sound-banks) to create a mixed bank.

## Legal

M.U.G.E.N is © Elecbyte. Third-party libraries retain their license notices;
see [third_party/README.md](third_party/README.md). Game assets belong to their
respective authors and are not part of this source change.
