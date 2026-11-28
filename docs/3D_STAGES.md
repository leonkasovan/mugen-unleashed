# Using 3D stages

Mugen Unleashed can draw a glTF 2.0 model as a stage background. The fighters, boundaries and camera still use the normal 2D stage rules. This is an extension based on Ikemen GO's 3D stages; it is not supported by the original Elecbyte executable.

## Install and test an existing stage

1. Use a build with model support (see the [platform table](#platform-support)). In your game directory, open `data/mugen.cfg` and check the existing `[Video]` section:

   ```ini
   [Video]
   RenderMode = OpenGL
   ```

   If `data/mugen.<platform>.cfg` also sets `RenderMode`, change it there too: the platform overlay wins. Neither `System` nor `OpenGLScreen` draws 3D models.

2. Copy the stage `.def` and its `.glb` or `.gltf` into `stages/`. Preserve the layout supplied by the author, including any `.bin`, textures, `.sff` and music files. Use exact filename casing, even if the pack worked on Windows. The stage's `[BGdef] model` can name the model relative to the `.def` directory.

3. Add the **stage `.def`**, not the model file, to the existing `[ExtraStages]` section of `data/select.def` (or the roster selected by your motif):

   ```ini
   [ExtraStages]
   stages/my_stage.def
   ```

   You can also test without changing the roster. From the game directory, run a quick match with two installed characters. For example, from Windows Command Prompt:

   ```bat
   mugen-win32.exe -nosound -p1 kfm -p2 kfm -s my_stage.def
   ```

   Substitute your executable and character names as needed. For a stage directly inside `stages/`, pass just the `.def` filename to `-s`: the engine adds `stages/`.

## Make a simple 3D stage

1. Export a glTF 2.0 model from your editor. Start with a single scene, a simple mesh with a floor at model Y = 0, and a base color or PNG texture. Use `.glb` with embedded textures if possible; if you export `.gltf`, keep its external buffers and textures at the paths it references. Put the model at `stages/my_stage.glb`.
2. Copy a working stage `.def` (for example, `stages/kfm.def` from the standard game data) to `stages/my_stage.def`. Keep the normal stage settings, especially `[Camera]`, `[PlayerInfo]`, `[Bound]` and `[StageInfo]`. Give the copy a new name in `[Info]` and add or update the following keys in the existing sections; do not create a second `[Camera]` or `[BGdef]`.

   ```ini
   [Camera]
   fov = 40
   near = 0.1
   far = 10000
   yshift = 0

   [BGdef]
   model = my_stage.glb

   [Model]
   offset = 0, -2.13, -10
   scale = 1, 1, 1
   ```

   For a model-only test, remove the copied stage's `[BG ...]`, `[BGCtrlDef ...]` and `[BGCtrl ...]` sections so its sprites do not cover the model. `[BGdef] spr` is optional for a model-only stage; keep it if the stage uses an SFF portrait or sprite layers. A model-only stage does not need any `[BG ...]` elements.

3. Run the quick match above and adjust placement. These numbers are a starting point, not a fit for every export:

   | Setting | What to adjust |
   |---|---|
   | `[Model] offset = x, y, z` | Use X to center the scene. Set Z to a negative, nonzero value to put it in front of the camera; a more negative Z puts it farther away. Adjust Y to line up the model floor with the fighters' feet. |
   | `[Model] scale = x, y, z` | Start with a uniform scale (`1, 1, 1`); change all three values together if the model is too big or small. |
   | `[Camera] fov` | Vertical field of view in degrees (default `40`). Higher values show more of the model. |
   | `[Camera] near`, `far` | Positive clipping distances (defaults `0.1`, `10000`); keep `far` greater than `near`. Check these if geometry disappears as the camera moves. |
   | `[Camera] yshift` | Vertical shift of the projection (default `0`). Leave it at zero for the first test. |

   When the model loads and `[Model]` is present, the engine recalculates `[StageInfo] zoffset` from the model's Y/Z offset, FOV, `yshift` and `localcoord` height. The example puts the floor at about `zoffset = 190` in a stage with `localcoord = 320, 240`, assuming the floor is at model Y = 0. Tune the model placement rather than editing `zoffset` alone. Walk to both sides of the stage and check camera motion, zoom and whether the mesh covers the full view. The floor mesh is visual only; it does not change where characters can move.

## Mix models, sprites and animation

- **Layering:** The first glTF scene is the main scene. Nodes with no `extras.layerNumber` use layer `0`; layers `-1` and `0` draw behind the fighters, under the back-layer `[BG ...]` sprites. Set a node's `extras.layerNumber` to numeric `1` for foreground geometry. The second glTF scene also draws in front of the fighters.
- **Animation:** glTF animations play by default. To enable/disable an animation or show/hide a node on a schedule, assign it a numeric `extras.id` in the model and target that ID with `[BGCtrl3D]`. For example, this hides node ID `7` at stage tick `120`:

  ```ini
  [BGCtrl3D HideProp]
  type = Visible
  ctrlid = 7
  time = 120
  value = 0
  ```

  Use `type = Anim` for animation IDs. `value = 1` shows a node or enables an animation; `0` hides or disables it. `time = start, end, loop` uses stage ticks, with an inclusive end; omit `end` to apply the change at one tick. An omitted loop uses the preceding `[BGCtrlDef]`'s `looptime` if there is one. The setting does not automatically undo itself at the end of the interval.
- **Lighting:** A model with no usable lights or environment is drawn unlit. On desktop OpenGL, `[Model] environment = sky.hdr` can load an equirectangular Radiance HDR panorama (OpenGL 3.0 required); `environmentintensity` defaults to `1`. `[Video] EnableModelShadow = 0` disables desktop model shadow maps; it is not the switch for 3D stages.
- **2D fallback:** A model that cannot be drawn does not generate a replacement background. Author `[BG ...]` sprite layers if you want 2D content to remain when the model is unavailable. Those layers also draw when the model works, so avoid an opaque, full-screen sprite on an overlying layer if you want the 3D background to stay visible. For a full 2D alternative, ship a separate stage `.def`.

## Platform support

All profiles use `RenderMode = OpenGL` in the game config, including the GLES and Vita profiles.

| Build | How to get model support | Limitations |
|---|---|---|
| Windows and Linux desktop OpenGL | Enabled by default in desktop Makefile builds (`MUGEN_MODEL3D=1` when `MUGEN_GLES=0`). | Reference profile; shadows and HDR environment maps still depend on GPU capabilities. |
| Linux with GLES 3.0 | `make MUGEN_GLES=1 MUGEN_MODEL3D=1`. The ARM64 `port\arm64\build.bat` enables models by default. | No model shadow maps or HDR environment maps. |
| Android | `port\android\build.bat --model3d` (the port already builds GLES 3.0). | No model shadow maps or HDR environment maps. Include the stage assets in the game data used by the app. |
| PS Vita | `port\psvita\build.bat` enables the basic model profile by default. | Rigid meshes, node animation and morphs are supported; skinned models are rejected. No lighting, outlines, model shadow maps or HDR environments. The [Vita shader compiler](../port/psvita/README.md#required-on-the-vita-the-runtime-shader-compiler) must be available. |

For handheld targets, start with small textures and simple geometry and test on the device. A compressed `.glb` file size does not tell you how much memory its textures use once decoded. The model renderer's feature matrix and validation record are in `docs/MODEL3D_IMPLEMENTATION.md`.

## If the stage is black or missing

Check `mugen.log` from the test run before changing placement. `Stage loaded OK` alone does not mean the model loaded. Look for `3D model loaded` and `Background: 3D model` as well.

| Symptom or log message | What to check |
|---|---|
| Stage is not in the menu | Verify the active roster's `[ExtraStages]` entry points to the `.def`, or try the quick-match command. |
| `Can't find model` | Check `[BGdef] model`, the model's location relative to the `.def`, and filename casing. |
| `3D models are unavailable in this build` / `requires the OpenGL renderer` | Use a model-enabled build; check the effective `RenderMode`, the platform overlay and video initialization messages. |
| `3D model rejected` | Read the preceding messages for missing buffers/textures, invalid glTF, a memory budget limit, an unsupported skin on Vita or a renderer error. Try a small, simple GLB with an embedded PNG texture to isolate the issue. |
| Model loaded but the view is empty | Check that the first glTF scene contains the mesh, that it is in view (negative Z offset and valid clipping distances), and that a background sprite is not covering it. |
