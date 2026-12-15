# Refactoring and Merge Plan

Reviewed against `6da4d06` (`refactor sprite geometry`). This is a plan, not a record
of implemented refactors. Locate functions by name and recheck their callers
before editing; line numbers are not part of the plan.

## Recommendation

**Start with two small changes: deduplicate the equivalent character helpers (§1),
then add an inline keyed-array accessor for matching callers (§2).** Keep them in
separate changes. They have clear contracts and can be checked without a device or
a live GL context. Do not start with a tree-wide search-and-replace.

Next, add tests that pin existing behavior before changing allocation (§3), I/O
(§5–6), or shader failure paths (§4). Make the tests pass on the pre-refactor tree
first. Treat a behavior fix, such as closing SND's leaked handle on a short read,
as a separate change, not a side effect of sharing code.

Defer the broad screen and renderer merges (§8–10). The duplication is real, but
most of the important differences sit outside the obvious shared code. Extract
small, proven pieces as they are needed. Keep the rest separate unless a concrete
maintenance or performance benefit justifies the additional tests and port work.

| Order | Scope | Decision |
|---|---|---|
| A | §§1–2: character helpers and keyed-array access | Proceed with the matching cases only. |
| B | §§3–6: dynamic arrays, model shader builders, buffered I/O, WAV | Add focused regression cases first; change one contract at a time. |
| C | §7: 3D scenes | Share list parsing and PalFX conversion after caller-level tests; leave projection and draw policy local. |
| D | §§8–10: screens, software rasterizer, GL/GLES | Test first; extract only identical operations. No broad merge is proposed. |

## Rules for every change

- Preserve M.U.G.E.N 1.1b1 behavior, including documented quirks. Keep arithmetic
  order, float stores and promotions, log text, failure returns, and call order.
  Mark any intentional divergence as a fix or port change.
- Keep original entry points, signatures, address comments and corresponding
  declarations in `src/symbols.h`. Do not change asserted 32-bit layouts. An
  unasserted 64-bit build is not evidence that a layout-dependent change is safe.
- Keep alternative backends and feature profiles separate. In particular,
  `model_stub.c` is the model-off implementation, not duplicate code to delete;
  `glrender.c` and `gles_render.c` are separate backends. Keep GL calls out of
  CPU-only helpers such as `gl_mvp.c`.
- Put temporary files, logs and test artifacts under `build/tmp/`. Use separate
  output directories for parallel runs and delete only artifacts you created.
  Do not overwrite committed fixture hashes to make a candidate pass.

## A. Mechanical changes

### 1. Character and string helpers

- Replace the equivalent `is_blank` checks in `cnsparse.c` and `trigger.c` and
  `Font_IsSpace` in `font.c` with `Char_IsSpace`. Replace `cnsparse.c`'s `lower`
  with `Char_ToLower`. These helpers test only values in `1..127` with the
  corresponding `<ctype.h>` operation.
- Keep `zss_lex.c`'s explicit ASCII fold independent of locale. Do not replace it
  with `Char_ToLower`. The other lowercasing loops in BGM, animation, console,
  select, state-controller, trigger and ZSS code are separate candidates: match
  signedness, bounds, separators and termination before replacing any of them.
  `Str_ToLowerCopy` passes plain `char` to `tolower` and does not append a NUL;
  `selectupdate.c` passes `unsigned char` and also normalizes separators. Do not
  silently change `Sdlmix_Classify`'s existing extension buffer behavior.
- **Gate:** Win32 and Linux x64 builds, [`test_zss_lex.sh`](tools/test_zss_lex.sh),
  [`test_zss_controller.sh`](tools/test_zss_controller.sh) and
  [`test_ini_groups.sh`](tools/test_ini_groups.sh). Pin ASCII case, whitespace,
  zero and high-bit byte handling for any shared operation. Startup logs are a
  smoke check, not a substitute for parser coverage.

### 2. Keyed-array element access

- Add an unchecked `static inline` accessor in
  [`src/keyedarray.h`](src/keyedarray.h), e.g.
  `void *KeyedArray_At(const KeyedArray *list, int index)`. Keep the existing
  `list->data + list->elem_size * index` signed arithmetic and leave layout,
  cache and iteration rules alone. Inline avoids a new link dependency in
  subset harnesses.
- Start with matching wrappers such as `Sprite_At`, `Palette_At`,
  `Soft_SpriteAt`, `Blend_SpriteAt`, `Bg_SpriteAt`, `Font_SpriteAt`,
  `Gfx_SpriteAt`, `Glr_SpriteAt` and `Video_SpriteAt`. Keep any additional
  indirection, checks or global selection in wrappers such as `Prim_Target`,
  `snd_entry` and `soundcache.c`'s `entry`. Review direct expressions separately:
  the GLES atlas lookup and rollback have `size_t` multiplication, and the
  GLES present path has its own guard. Do not convert those mechanically.
- **Gate:** Win32 and a 64-bit build; run the
  [`ABI layout probe`](tools/test_abi_layout.sh), ZSS controller harness and
  [`sprite-cache harness`](tools/test_sprite_cache.sh). The sprite-cache test
  calls through `Sprite_At` but does not link `keyedarray.c`.

## B. Isolated helpers with failure-path tests

### 3. Dynamic arrays

- Compare `DynArray_Create` / `DynArray_Push` (`misc.c`), the private BGM push
  (`bgmthread.c`), `Con_Reserve` and `PtrArray_*` (`console.c`), and
  `KeybindList_Create` / `Keybind_Add` / `Keybind_Remove` (`keybind.c`). Share
  growth and move mechanics only after pinning their failure and return rules.
  Do not route all constructors or wrappers through one policy.
- Preserve the existing initial capacities (generic fallback 8; keybind 10;
  console pending `0x10` and history `0x40`), doubling, `g_outOfMemory` updates,
  partial-allocation behavior and `DynArray` layout. Keep BGM's rollback of the
  key append if the corresponding value append fails.
- `DynArray_Push` returns its source argument. `PtrArray_Push` copies from
  `&elem` and returns the destination slot. `PtrArray_RemoveAt` returns 0 on
  success and does not free the pointee; `Keybind_Remove` frees the command and
  returns 1 on success. `PtrArray_FreeAll` frees the pointees and resets the
  count but retains the backing storage and capacity. Keep the original wrappers.
- **Gate:** Add cases for growth, removal, clear-and-reuse, OOM flags and BGM's
  second-append failure. Update and run
  [`test_sdl2audio.sh`](tools/test_sdl2audio.sh) and
  [`test_sdl2input.sh`](tools/test_sdl2input.sh) with any new link dependencies.
  Neither currently links `misc.c`; the input harness supplies a
  `DynArray_Create` stub, so don't link both definitions. Run the ABI probe
  and exercise the actual console/BGM settings routes when available.

### 4. Model shader compile/link

- Restrict the initial change to `Model_BuildProgram`,
  `Model_BuildShadowProgram` and `Model_EnvProgram` in `model.c`. Extract static
  compile and link/status helpers; leave program ownership, attribute binding
  and uniform lookup in the callers. Preserve the main program's two source
  parts, the other programs' single source parts, and the environment's single
  `VertCoord` binding rather than the full attribute table.
- Preserve create → compile/attach/delete → bind attributes → link, the exact
  compile and link logs and their buffer size. On vertex, fragment or link
  failure, delete the program **and clear the stored program ID** in the main
  and shadow builders; the environment builder deletes its local program and
  returns 0. Don't share sprite shader loaders in this change: desktop/Vita
  and GLES have different shader lifetimes, publication rules and effect
  state, and marker replacement is already shared.
- **Gate:** Add mock-GL cases for vertex compile, fragment compile and link
  failures for each builder, checking the logs, cleanup and stored IDs. Run
  [`test_model.sh`](tools/test_model.sh) for desktop, `MODEL_TEST_GLES=1` and
  `MODEL_TEST_BASIC=1` in separate output directories. These are mainly
  success-path tests; on a capable desktop context, explicitly exercise the
  shadow path and run the probe with `MODEL_TEST_ENV` pointing to the generated
  `environment.hdr`. Exit 77 means skipped, not passed. If sprite shader loaders
  are touched separately, add
  [`test_gl_errors.sh`](tools/test_gl_errors.sh) and check the affected ports.

### 5. Buffered SFF and SND loads

- Share the open/size/allocate/read/wrap sequence in `stream.c` only if its
  policy is explicit. `Sff_LoadFileExact` serves file-backed and buffered paths,
  including atlas sibling/fallback attempts. Its buffered path is bypassed for
  select loads. `Snd_Load` has a separate `g_sndBufferedRead` flag and rejects
  nonpositive sizes before allocating. Keep these choices at their call sites.
- On a full read, SFF ignores a `fclose` failure while SND rejects it. Do not
  impose one policy on both. On a short read, SFF closes the file but SND's
  `fread(...) != 1 || fclose(...) != 0` short-circuits before closing. Either
  preserve that behavior in the extraction or fix it in a separate, documented
  commit that evaluates read and close separately. Keep the post-open rewind,
  single ownership via `owns_buf`, and free the buffer if `Stream_OpenMemory`
  fails. Keep non-buffered opens file-backed.
- **Gate:** Exercise the actual loaders with buffering on and off, including
  selected SFF and atlas fallback. Inject short reads, failed closes after a
  full read, allocation and stream-wrapper failures; check results, ownership
  and cleanup for each caller. [`test_asset_errors.sh`](tools/test_asset_errors.sh)
  complements but does not replace these cases. `-nosound` quick VS covers SFF
  but skips the engine's `Snd_Load` calls. Character SND banks use
  `Snd_ParseWithPolicy` directly, so playing a character sound is not proof that
  `Snd_Load` took its buffered path.

### 6. WAV and audio helpers

- Share the RIFF FourCC constants and, where equivalent, the bytes-per-sample
  primitive used by `Wav_SampleSize` and `Bgm_SampleBytes`. Keep the order
  `0x04` → 1, `0x08` → 2, `0x10` → 4, `0x20` → 8 and preserve each fallback
  and signed/unsigned conversion. Do **not** merge the existing frame-size
  entry points: `Audio_FrameSize` skips the `0x04` test. For format `0x06`,
  `Wav_FrameSize` returns `channels` but `Audio_FrameSize` returns
  `6 * channels`. Keep the resampler's 8-bit handling and original signatures.
- Keep `Snd_RepairWav` and `Wav_ReadInfo` traversal policies separate. The repair
  scan stops at the first `fmt ` chunk and advances over padding; the parser
  keeps scanning for `data` and has different logical-position rules for odd
  chunks. Preserve error codes, stream positions and the repair's silent-frame
  length fix. Don't generalize `wav_reader_close` unless it preserves its PCM
  guard. SND entry wrappers may use the accessor from §2, independently.
- **Gate:** Test the production frame-size, parser and repair paths with mixed
  format bits, unknown formats, odd/truncated chunks, and zero-frame mono U8.
  Use [`test_bgmstream.sh`](tools/test_bgmstream.sh) and
  [`test_soundcache.sh`](tools/test_soundcache.sh) as applicable, and smoke-test
  WAV/MP3/Ogg playback on a supported build. PlaySnd in the CNS/ZSS harness
  stubs the audio API; it is not a WAV repair or mixer test.

## C. 3D scene helpers

### 7. Background and stage scenes

- A shared count-returning float-list parser is reasonable. `strtod` already
  accepts leading spaces and tabs, so explicit pre-skipping is not the main
  distinction. `Bg3D_ReadFloats` parses into a temporary vector and its callers
  commit only complete triples; `Stage3D_ReadFloats` writes each parsed value
  in place, leaving defaults for the unparsed suffix. Preserve those policies.
  If sharing integer parsing mechanics, keep `strtod`-then-cast and the
  separate `[BGCtrl3D] time` initialization.
- Share the PalFX-to-`ModelFx` conversion with the same `NULL` defaults and
  scaling. Keep Vita's avoidance of applying PalFX twice during compositing.
  Do not share perspective math without bit-identical results: the stage stores
  aspect and near-minus-far as `float` at points where the background uses
  inline expressions. `Bg3D_Rotate` mixes columns in a column-major matrix.
  Preserve the outline-width formula and the background's explicit eye `-offset`;
  stage passes `NULL` to derive its eye from the view.
- Keep model lookup, ownership, Vita's direct/scaled target selection, and
  draw dispatch with each caller. Stage layer 0 draws shadows then
  `(0,-1,0)` and `(0,0,0)`; layer 1 draws `(0,1,0)` and `(1,1,1)`. These are
  `(scene, model layer, default layer)` triples, also used by the Vita blend
  preflight. Background draws `(scene, layer, 0)`. No shared draw wrapper is
  needed. Guard shared scene code with `MUGEN_MODEL3D`, including new `.c` files
  picked up by source globs, and verify the model-off link.
- **Gate:** Add fixtures for missing, partial, malformed and complete values;
  assert each caller's matrices, PalFX and draw tuples. The model harness
  draws model fixtures directly; it does not link the two scene callers when
  models are enabled. Compare fixed-frame captures on **both** a model stage
  and a model motif/storyboard against a pre-refactor port build, not original
  M.U.G.E.N, which has no 3D extension. Do the affected builds in the matrix
  below, and test Vita's direct/scaled paths if those change.

## D. Defer broad screen and renderer merges

### 8. Screen and team helpers

- First candidates: the common Result/Win fade-update block and the identical
  Continue/Win palette-halving loop. `result_fade_out`'s literal `1` is
  `FADE_PALETTE`; share fade-start writes only where loop state updates match.
  `Screen_Run` does not use the screen update callback's return as a loop-exit
  result; keep that contract. If extracting setup defaults, preserve the
  callbacks, timeout overrides, allocation failure checks and cleanup order
  in each caller. Don't combine this with fixing runners that ignore setup
  failure.
- Keep full team placement in the callers. Continue (state 5500) doesn't
  activate its own team or force `no_keyctrl`; it places and turns the partner
  before moving the lead away from center. Win (180) and Result (180/170)
  activate present players and finish the lead's placement before resetting
  the partner. Both still use the lead's facing when a partner exists. Keep
  state/reset/facing order and the difference between Result's cast and
  float expressions and the other screens' `Ftol`/explicit `double` arithmetic.
- Continue/Win and Result match palette selection and serial increments at
  factor `0x80`, but the manual unsigned shift wraps where the signed multiply
  in `PalGroups_MulColor` can overflow. Extract the Continue/Win loop unchanged;
  leave Result on `PalGroups_MulColor`. Keep mask-word selection and log text.
- **Gate:** Require evidence that each touched screen was entered, including
  a partner case for placement. Check player positions, facing, state and palette
  values directly. Startup and quick VS do not cover these paths.
  [`compare_logs.py`](tools/compare_logs.py) compares unordered normalized
  fragments, so it cannot verify numeric state or event order.

### 9. Software sprite rasterizer

- The two paletted drawers share clipping/fixed-point setup and parts of
  their scale and rotation structure. Start with identical arithmetic such as
  `Soft_StartPixel` / `Blend_StartPixel` and the skip-fraction helpers. Preserve
  multiply/divide order, rounding, masks and flip direction. Keep all original
  entry points, `Sprite_DrawSoft8` dispatch, and the separate true-colour path.
- A pixel callback alone is not enough to share the loops. Plain scale can
  clamp the source row, while subtractive/additive scale don't; the Android/Vita
  plain-path guards can skip a destination row without advancing `v0`.
  `Soft_Rotate` has a finite-input check that is not mirrored by the additive
  wrappers, which also have special alpha shortcuts. Preserve transparent index
  zero versus opaque drawing, flipped/rotated masking, and clipping quirks.
  Keep loop policies local; prefer dedicated inner loops unless a shared
  alternative is shown to preserve pixels and performance.
- **Gate:** Add direct paletted pixel fixtures linking **both** `softrender.c`
  and `softblend.c`: opaque, masked, subtractive, additive/alpha, clips, flips,
  scaling, and rotation. [`test_render_baseline.sh`](tools/test_render_baseline.sh)
  and [`test_zoomdiff.sh`](tools/test_zoomdiff.sh) link `sdl2surface.c`, not
  those rasterizers. `test_render_host.sh` is closer but does not cover the
  shared paletted loops. Keep all as smoke checks, not the merge gate. Measure
  any hot-loop change on the handheld with alternating runs; no speed claim
  from one run or a mean over mostly skipped frames.

### 10. Desktop GL and GLES

- Share pure math only, e.g. identical rectangle endpoint calculations in
  `prim.c` and `gles_render.c` after a field-by-field comparison. Reuse existing
  geometry helpers (`DrawParams_QuadSpecial`, `GlQuad_*`), `Gfx_SetClipRect`
  for clip clamping and `GlImage_Size` for size checks. Keep desktop primitive
  guards, GL calls, context lifecycle, shader state and submission per backend.
- Don't unify texture memory accounting: desktop intentionally charges each
  successful upload, including reuse, using the internal format; GLES replaces
  the old booking and uses the upload format. Keep the reference's reported
  peak and GLES's zero clamp. Keep backend-specific scissor coordinate transforms
  and empty-span handling; GLES can scale against the drawable viewport or a
  reduced FBO. Desktop capture forces alpha to `0xFF`; GLES preserves readback
  alpha and can expand a reduced FBO. Verify window/FBO row order separately.
  `OpenGLScreen` is a separate desktop CPU-buffer presenter, not a GLES
  `Gl_Present` mode. Keep the desktop-only 1D upload path.
- **Gate:** Build desktop GL and GLES; run
  [`test_prim_math.sh`](tools/test_prim_math.sh), [`test_gl_mvp.sh`](tools/test_gl_mvp.sh)
  and [`test_gl_errors.sh`](tools/test_gl_errors.sh) for affected math or backend
  code. Add [`test_gles_smoke.sh`](tools/test_gles_smoke.sh) for real EGL
  present/capture and check the visible window on a GLES device if presentation
  changes: a correct FBO screenshot does not prove the window was swapped.
  [`test_batchplan.sh`](tools/test_batchplan.sh) and
  [`test_batchprof.sh`](tools/test_batchprof.sh) cover planning and counters,
  not submission or GPU output.

## Build and verification matrix

Use [`docs/BUILDING.md`](docs/BUILDING.md) for real build commands and the
[CI workflow](.github/workflows/build.yml) for headless configuration. Use Win32
as the fidelity reference; include Linux x64 and applicable Android/Vita build
paths for shared code. Include Win64 when touching layout or pointer arithmetic.

| Configuration | Model settings and what it verifies |
|---|---|
| Win32 MinGW and native Linux x64 desktop GL | Desktop builds default to models on; check the full profile. |
| Native Linux GLES | Use `MUGEN_GLES=1 MUGEN_MODEL3D=1` explicitly (bare GLES defaults models off). Also do a `MUGEN_MODEL3D=0` link check after changes to model interfaces or source files. Use separate build directories for comparisons. |
| Linux ARM64 | `port\arm64\build.bat` enables GLES and models by default. Cross-building does not verify presentation or performance on the device. |
| Android | The normal build enables GLES; run `port\android\build.bat --model3d` if model code is touched. The Linux Android host suite is useful but is not an APK/device test. |
| PS Vita | `port\psvita\build.bat` enables the basic model profile by default; bare Vita CMake defaults models off. `MODEL_TEST_BASIC=1` and [`test_model_vita_api.sh`](tools/test_model_vita_api.sh) are host tests, not VitaSDK builds or device runs. |

For original behavior use the same game data, scenario, seed (where supported)
and timeout for both runs. Compare the original and candidate logs, then add
specific state assertions or fixed-tick captures for behavior those logs don't
show. Compare port extensions against a pre-refactor port build. Report results
as **passed**, **failed**, or **not run/skipped**, distinguishing full builds,
host fixtures and device checks. A skip is not a pass.

### Review-time baseline (unchanged tree)

- Passed: Win32/Win64 ABI layout probe; Win32 INI, ZSS lexer, asset-errors,
  batch planner/profiler and GL/primitive math harnesses. The scaler and render
  baseline matched all 21 and 3 committed fixtures, respectively. The Win32
  lexer invocation needed `-Umain` to undo the SDL pkg-config entry-point rename.
- Not verified: the ZSS controller harness requires LTO, unavailable in the
  installed Win32 compiler. No full target builds, device tests or original
  log comparison were run for this review (`install/mugen.exe` was absent).
- These are baseline observations only. The new failure-path, caller-level and
  pixel fixtures called for above still need to be added before those changes.
