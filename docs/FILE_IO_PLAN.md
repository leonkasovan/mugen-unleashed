# File I/O and PhysicsFS integration plan

**Status:** implemented on branch `feature/assetio-physfs`. The native seam and
the optional ZIP backend are in the tree; see "What landed" at the end for what
is verified, what is not, and what is still deferred.

## Recommendation

Keep `Stream` as the engine's parser-facing abstraction. Add a narrow, read-only asset I/O layer underneath it, with native I/O as the default and PhysicsFS as an optional backend for explicitly mounted ZIP packs. Do not turn the engine's filesystem into a VFS wholesale: writable state, platform bootstrap, and the original character-ZIP loader have different semantics.

The first release should supplement an existing loose game tree with one explicitly selected ZIP laid out like the game root (`chars/`, `stages/`, `data/`, etc.). Do not promise a ZIP-only install, automatic pack discovery, or live mounting during play. Only document asset types that are supported end to end. A complete playable character/stage fixture is the release gate, not merely a successful archive open.

## What is already here

- [`src/stream.c`](../src/stream.c) and [`src/stream.h`](../src/stream.h): reconstructed read-only streams for stdio, memory and minizip entries. `Stream` has a 32-bit layout assertion. INI/DEF, CNS/AIR, sprite and sound loaders already reach it. Native modes matter (`rt` versus `rb`), and the legacy memory and ZIP cases have different line-reading and seek behavior. The legacy SDL adapter has intentional seek quirks; Android takes a separate adapter path.
- [`src/file.c`](../src/file.c): `File_Find` probes base directory → motif directory → `./` → `data/`, subject to its existing absolute-path and drive-letter rules. `Sff_FindAndLoad` checks the `atlas.` sibling per candidate and can continue lookup if loading fails. [`src/compat_file.h`](../src/compat_file.h) handles backslashes for native opens on POSIX. A backend must not reorder these searches or replace an openability probe with an existence-only test.
- [`src/char.c`](../src/char.c): a legacy character ZIP is not a mounted game root. The loader reuses one minizip stream, switches its active entry and has distinct behavior for missing entries, common files and ZSS. Keep this path and its regression fixtures intact. An outer pack containing an inner legacy character ZIP is out of scope for the initial release; use normal character directories inside the outer pack.
- [`third_party/physfs`](../third_party/physfs): currently untracked in this checkout; its `CMakeLists.txt` declares **3.3.0**, not a verified upstream revision. The zlib-licensed source offers ordered directory/archive mounts, `openRead`, byte reads, absolute seeks, length, stat and enumeration. Virtual paths use `/`, disallow dot/parent components and native device syntax, and symlinks are disabled by default. ZIP uses the bundled miniz implementation. The platform sources include Win32, Unix/POSIX, Android and Vita; that is not evidence that all project toolchains build it. The plan requires no modifications or upstream contributions to the vendor tree.

## Design contract

1. **Separate path intent.** Provide explicit `Native` and `Asset` open/probe entry points rather than routing arbitrary `fopen` calls by extension or changing `Compat_Fopen`. A path returned by `File_Find` is a candidate asset path, not a guaranteed OS filename. Keep its logical spelling and parent for sibling references and diagnostics rather than returning `PHYSFS_getRealDir()` (which may identify an archive, not a readable OS path). For migrated probe-then-open callers, carry the selected backend and candidate in a resolved asset result, or hand off the opened handle; do not probe through the asset layer and then reopen the result with stdio.
2. **Keep native behavior first, per candidate.** With no pack mounted, native opens and probes take exactly the old path. With a pack, try the loose candidate first, and consult the pack on a native not-found result only; do not silently hide permission/I/O failures. Apply that rule independently to each candidate and preserve atlas-sibling priority. Document collisions: a packed file at an earlier M.U.G.E.N candidate can beat a loose file at a later one; a packed `atlas.foo.sff` can beat a loose `foo.sff` at the same candidate. Pin this in tests.
3. **Translate only eligible virtual paths.** At the archive boundary, translate backslashes and common `./` prefixes; do not reinterpret native absolute, drive, UNC, Vita device paths, or escaping `..` as archive aliases. Capture native-path intent before legacy resolution strips a drive prefix. Initially keep paths with parent components native-only; use real pack fixtures to decide whether to support bounded lexical parent resolution later. Define exact-case ZIP lookup, UTF-8 and duplicate-case policy; do not add global case folding. Keep PhysicsFS symlinks off and do not fall back to an arbitrary OS path synthesized from a ZIP entry.
4. **Keep writable and bootstrap data native.** This includes `data/mugen.cfg` and the platform overlays, `cmdline`, editable INI, saves/learned AI, screenshots, logs, diagnostics and Android extraction/folder markers. Preserve embedded config extraction, no-replace publication and per-key merging. Read and write the same native config source even if a pack contains that name. Leave `selectupdate.c`'s directory scanning and native file rewrite native initially; require explicit select entries for packed characters. No `PHYSFS_setWriteDir()` in the first release.
5. **Define the new handle contract.** A private `FileIO`/`AssetIO` handle should expose byte reads, 64-bit tell/seek/length, close, and a way to distinguish EOF, not-found and I/O error. Document lifetimes and whether each adapter borrows or owns the handle. At `Stream`, default to the current stdio branch for loose files. Add a distinct packed-stream kind using opaque pointer storage without growing or shifting the original struct (e.g. an ABI-neutral union in an existing pointer slot; never cast a PhysicsFS handle to `FILE *`). Adapt byte I/O to `Stream`'s element counts, text lines and `g_streamError`, with checked narrowing for legacy `long`/`int` offsets. The pack backend is binary underneath; explicitly define CRLF, lone CR, EOF and seek behavior for its `rt` view rather than passing it through the old memory/ZIP branch. Do not change existing native or memory behavior to make the new branch fit.

## Implementation sequence

| Phase | Work | Exit criterion |
|---|---|---|
| 1. Native-only seam | Add explicit native/asset entry points and route the first read-only probes and loaders through them. Split native config/editable INI from asset INI opens; audit mixed-purpose callers instead of implicitly switching every `Stream_OpenFile`. Keep `File_Find` policy above the backend. | Existing Windows reference log diffs and standalone parser/asset tests are unchanged; `sizeof(Stream)` and offsets still match on win32. |
| 2. Optional ZIP backend | Pin the upstream vendor revision and license. Build static, ZIP-only, off by default initially (e.g. `MUGEN_PHYSFS=1`); do not require SDL3. Add the matching Makefile object/archive, static-link dependencies/order, dependency files, config-stamp flag and alternate engine link targets. Add a shared CMake helper for Android JNI, Android host tests and Vita; disable unused tools/docs/shared library and archivers. Hook an explicit pack option into startup; make a build without the feature reject that option clearly. | Native-only builds remain unchanged; enabled builds read stored and deflated entries through both asset probe and `Stream`; a requested missing/invalid ZIP is reported as a startup error. |
| 3. Playable pack slice | Wire character/stage/motif/storyboard read paths that use external read-only DEF/CNS/ZSS/AIR/SFF/SND assets, keeping lookup and parser quirks intact. BGM already reaches `Mix_LoadMUS_RW` through `bgmstream.c`/`bgmplugins.c`; add a genuine SDL2 `RWops` adapter for packed binary handles, not the legacy int-based callbacks. Use the same adapter with `TTF_OpenFontRW` for packed fonts (a common motif dependency). Retain the original loose paths and wrapper ownership rules. | Boot and play a fixture pack from a loose game tree, including its actual font/audio dependencies and a native save; verify lookup and fallback parity. |
| 4. Expand deliberately | Handle WebM in `video_bg.c` via FFmpeg custom AVIO with read/seek/size and worker-safe teardown; glTF in `model.c`/`model_asset.c` via cgltf file callbacks and bounded image reads, including external resources; then opt in read-only shader and Lua sources case by case. Lua needs a chunk-name/source-loader policy; do not silently redirect `io`, `loadfile`, `dofile` or `require`. Evaluate virtual enumeration, bundled APK/VPK packs, multiple packs, and legacy character ZIP migration separately. | Each newly supported asset type has loose and packed fixtures covering relative dependencies, errors and cleanup. |

### Mount lifetime and platform wiring

- Mount against the **effective game root**, after Android has applied the folder choice and after any command-line game-directory change (`src/main.c`, `src/system.c`). Keep a stable native archive path for unmount. Do not use `PHYSFS_getBaseDir()` as the game root or change OS working-directory/log behavior as part of this work.
- Let one session own its mounts. Tear down decoders/workers, caches and file handles before unmount/deinit, including failure paths and Android's `Folder_SwitchPending` path. On the next Android session, resolve the pack in the new tree; do not carry an old mount into a new folder. Renderer-only recovery must not remount. Avoid changing mount state while worker threads read, and do not share a backend handle across concurrent readers.
- Android's vendored platform entry expects a `PHYSFS_AndroidInit` pointer containing JNI environment/context, not desktop `argv[0]`. Keep the existing APK extraction and selected-folder policy; wire the JNI handoff only for enabled builds. Vita's backend uses `sceIo` and an `app0:/` base; pass explicitly resolved native locations and qualify real `app0:/` and writable-device paths with VitaSDK and hardware tests. Do not infer support from a host syntax pass.

## Verification and release checks

- Unit fixtures: zero-length file, short/object reads, sticky EOF and seek recovery, invalid/overflowed seek, text parity for LF/CRLF/lone CR, missing vs. unreadable/corrupt files, ownership on failed opens, backslash/`./` paths, native absolute/device paths, blocked traversal, case collisions, and stored vs. deflated ZIP entries. Test close-before-unmount and teardown in partial initialization.
- Resolver fixtures: all four fallback positions, same-candidate loose/pack collisions, packed atlas sibling priority and unreadable-atlas fallback, nested relative dependencies, malformed ZIPs, and unchanged legacy character ZIP behavior. A ZIP containing config names must not shadow writable config or extract files into the tree.
- Integration: compare stock and quick-VS logs against the reference with the feature off, and compare equivalent loose/packed assets on the same rebuilt binary. Exercise BGM/TTF seeking and repeated reopen/close; measure load time and memory for representative compressed SFF and streamed audio before making archive defaults. Keep generated fixtures and scratch output under `build/`.
- Build matrix: native Linux and Windows win32/win64, Linux ARM64 cross/GLES, Android host + NDK and folder-switch device smoke, VitaSDK + hardware smoke. Check backend both disabled and enabled where supported. Keep `sffcli` and `validate` native by default; update standalone test link lists when they compile `stream.c` or another new dependency directly. Document the feature flag, precedence, supported asset types and limits in `docs/BUILDING.md` and the user-facing asset documentation before release.

## What landed

Phase 1 and Phase 2 are in, plus the read-path slice of phase 3.

| Piece | Where |
|---|---|
| Asset layer: native handle first, pack second, virtual-path rules, mount lifetime | `src/assetio.h`, `src/assetio.c` |
| `STREAM_PACKED` kind, text rules for a binary backend, packed `SDL_RWops` | `src/stream.h`, `src/stream.c` |
| Asset probe/open in the resolver, atlas-sibling rule unchanged | `src/file.c` (`File_Exists`, `find_file`) |
| Asset INIs separated from the editable ones | `src/ini.c` (`Ini_OpenAsset`, `Ini_OpenAssetMode`) |
| Loaders converted to the asset open | `anim.c`, `bgmstream.c`, `char.c`, `font.c` (stream only), `matchload.c`, `motif.c`, `select.c`, `sff.c` (both buffered and streamed), `sound.c` (both), `sprite_shader.c`, `storyboard.c`, `system.c` (fight data) |
| `-pack <zipfile>` and the mount | `src/cmdline.c`, `src/system.c` |
| Build switch `MUGEN_PHYSFS=1`, ZIP-only vendored source | `Makefile`; `port/cmake/PhysFS.cmake` for the CMake ports (default OFF) |
| Fixture test | `tools/test_assetio.c`, `make check-assetio` |

Verified: the win32 build with the switch both off and on, `check-assetio` in
both modes (74 checks with a pack, 14 without), and a quick-VS run in which
`chars/kfm/kfm.cns`, `chars/kfm/kfm.sff`, `data/fight.def` and a stage SFF were
deleted from the tree and served from the pack — the log matched the loose run
after numeric normalisation, with `Mounted asset pack` as the only added line.
A PHYSFS=1 build with no pack also produced a log identical to the PHYSFS=0
build.

Not verified, and therefore not claimed: Linux, ARM64/GLES, Android and Vita
builds with the switch on (the sources are selected but never compiled here),
Android's `PHYSFS_AndroidInit` handoff (not wired), and behaviour on a real
device.

Still deferred, as the phases above say: TrueType fonts, WebM, glTF, Lua
sources, packed legacy character ZIPs, virtual enumeration, and multiple packs.
