# Motif editor (Windows only)

| Tool | Use it to |
|---|---|
| [`motifedit`](#motifedit--edit-systemdef-surgically) | Read and change keys in a screen pack's `system.def` without disturbing comments, layout or line endings. |
| [`motifpreview`](#motifpreview--see-an-edit-in-the-engine) | Run the engine against a copy of the game folder so an experiment never rewrites the install. |
| [`motifui`](#motifui--edit-in-a-browser) | Edit the main menu, character select and stage select screens in a local web page. |

A motif (`system.def`) configures every screen the engine draws: the title
menu, the VS screen, the character and stage select grids, the options screen.
It is hand-edited INI, so it carries comments, column alignment, CRLF line
endings and repeated `[BG ...]` groups. Editing it from a script normally means
rewriting the whole file, which turns a one-value tweak into an unreviewable
diff and silently loses the author's notes. These three tools exist so that a
change is a one-line diff, and so that seeing it never puts the install at risk.

> **Windows only.** The tools drive Win32 process and socket calls and are
> tested only there. Their sources refuse to compile elsewhere (`#error`) and
> the Makefile refuses the targets on a non-Windows build. This is a decision,
> not a gap.

## Build

From the repository root, with a Windows devkit on `PATH` (see
[BUILDING.md](BUILDING.md)):

```bat
set "PATH=C:\x86devkit\bin;%PATH%"
make motifedit motifpreview motifui
```

Into the normal target build directory:

```
build\mingw-sdl2\motifedit.exe
build\mingw-sdl2\motifpreview.exe
build\mingw-sdl2\motifui.exe
```

`motifui` looks for the other two beside itself, which is why they ship in the
same directory. For a debug tree use the same variables as the engine:

```bat
make DEBUG=1 BUILD=build\mingw-sdl2-debug motifedit motifpreview motifui
```

On a non-Windows target the targets explain themselves and stop:

```
> make MUGEN_TARGET=linux-x64 motifedit
error: the motif editor is Windows only (this build targets linux-x64).
```

## Test

```bat
make check-motif
```

Expected on a tree with a release engine built:

```
motif editor: all checks passed (56 ok, 1 skipped)
```

The skip is the debug error-path section, which needs a debug engine. Build one
and the gate picks it up:

```bat
make DEBUG=1 BUILD=build\mingw-sdl2-debug
make DEBUG=1 BUILD=build\mingw-sdl2-debug check-motif
```

```
motif editor: all checks passed (61 ok, 0 skipped)
```

The harness is `tools\test_motif_editor.ps1`. Run it directly to drive both
halves of the error-dialog guard explicitly:

```bat
powershell -NoProfile -ExecutionPolicy Bypass -File tools\test_motif_editor.ps1 ^
    -EngineExe build\mingw-sdl2-debug\mugen-win32-debug.exe ^
    -ReleaseExe build\mingw-sdl2\mugen-win32.exe
```

| Switch | Effect |
|---|---|
| `-BinDir D` | Where the test binaries are built (default `build\motif-test\bin`). |
| `-WorkDir D` | Scratch for fixtures and the engine copies (default `build\motif-test\work`). |
| `-SkipBuild` | Reuse the binaries already in `-BinDir`. |
| `-EngineExe P` | Debug engine; enables the "error goes to mugen.log, no blocking dialog" checks. |
| `-ReleaseExe P` | Release engine; asserts it still *does* block on the dialog. |
| `-GameDir D` | Game folder copied for the engine checks (default `install`). |

Everything the harness creates stays under `build\` and is removed as it goes.
It needs a compiler on `PATH`; without one it exits `77` (the repository's skip
code) and says so.

## `motifedit` — edit `system.def` surgically

```text
motifedit list   <system.def>
motifedit schema <system.def>
motifedit get    <system.def> <group> <key>
motifedit set    [--force] [--dry-run] [--no-backup]
                 [--expect-sha256 <hex>] <system.def> <group> <key> <value>
```

| Command | Result |
|---|---|
| `list` | Every group and key with the line number the engine reads. |
| `schema` | JSON for the three editable screens: group, key, kind, loader default, current value, and whether the file sets it. |
| `get` | The effective value, without any trailing comment. |
| `set` | Replace only that value. |

### What it preserves

The lookup rules are the engine's own (`src/ini.c`), so the tool edits the line
the engine actually reads:

- group and key names compare case-insensitively (the engine never sets
  `g_iniCaseSensitive`);
- the **first** matching key in a group wins — a later duplicate is dead, so
  the editor edits the first and leaves the duplicate alone;
- a line is a key only when the name is followed by a blank or `=` (so
  `menu.pos` never matches `menu.position`);
- a UTF-8 BOM before the first header is skipped for parsing but left in the
  bytes, so a Windows-saved pack can still be read.

A write replaces only the bytes of the value. The key's spelling, the blanks
around `=`, the inline comment, the file's line endings and its byte order mark
all survive. Re-saving a value that did not change writes **nothing at all** —
the file stays byte-identical and no backup appears.

Writes go through a sibling temporary file and a rename, and the previous bytes
are kept as `<system.def>.motifedit.bak`.

### Options

| Option | Effect |
|---|---|
| `--force` | Insert `key = value` as the last entry of the group when the group does not define the key. Without it a missing key is refused, so a typo cannot silently add one. |
| `--dry-run` | Print what would change and write nothing. |
| `--no-backup` | Do not keep the `.bak` (used for generated preview copies). |
| `--expect-sha256 <hex>` | Refuse to write unless the file still hashes to `<hex>`. |

### Exit status

| Code | Meaning |
|---|---|
| `0` | Success, or a no-op that needed no write. |
| `1` | The file could not be read or written. |
| `2` | Usage error. |
| `3` | The file changed since it was read. |
| `4` | The key or group is missing (and `--force` was not given). |

### Examples

```bat
:: what does this motif say the menu position is?
motifedit get install\data\system.def "Title Info" menu.pos

:: what would moving it do? (nothing is written)
motifedit set --dry-run install\data\system.def "Title Info" menu.pos 200,170

:: move it, keeping the rest of the line exactly as it was
motifedit set install\data\system.def "Title Info" menu.pos 200,170

:: guard against another editor having written the file meanwhile
motifedit set --expect-sha256 <hex> install\data\system.def "Title Info" menu.pos 200,170
```

### What the stale-file guard promises

The file is read once, hashed against `--expect-sha256`, and that same in-memory
snapshot is what gets written, so an edit made at any point **before** the read
is caught. An editor writing in the moment between the read and the rename is
not, because there is no lock: a check-then-replace always has that window. For
a single-user local tool that is the intended trade — holding an exclusive lock
over the whole read-modify-write would make the file unopenable in another
editor for as long as the tool ran. The backup makes the loss recoverable.

## `motifpreview` — see an edit in the engine

```text
motifpreview run   <game-dir> <system.def> [engine args...]
motifpreview stage <game-dir> <system.def> [--dir D]
```

`run` copies the game folder, stages the motif into the copy, starts the engine
there with `-r`, and removes the copy when the engine exits. `stage` builds the
copy only, for inspection.

| Option | Effect |
|---|---|
| `--keep` | Keep the copy and print its path. |
| `--stage-root D` | Where the copy is created (default `build\tmp`). |
| `--engine P` | Engine binary (default: `mugen.exe`, `mugen-win64.exe`, `mugen-win32.exe` or `ikemen.exe` in `<game-dir>`). |
| `-n`, `--dry-run` | Print the command line and the staged path, start nothing. |

### What the copy contains

The copy is the **whole game folder**, because that is what makes the preview
safe: the engine rewrites its own configuration (`data/mugen.cfg`, the platform
overlay) and writes `mugen.log` in the working directory, so running it inside
the real install would edit the player's settings. It runs in the copy instead,
and the original is never opened for writing.

Inside that copy exactly one file is added: the motif, staged under a directory
of its own.

```
build\tmp\motifpreview\data\motifpreview\<system.def>
```

The motif's *other* files (`spr`, `snd`, `fight`, `select`) are deliberately not
duplicated next to it. They keep resolving through the engine's own `data/`
fallback, exactly as they do for a motif that inherits the default art — so an
edit to `system.def` alone is enough to see that edit, and the copy is not a
second copy of the whole motif.

This was verified against the real binary before the tool existed: a motif
directory holding only `system.def` loads every screen, and breaking a value in
that staged file (not the original) stops the load — which is what proves the
staged file is the one read.

### The copy lives inside the project

Staging never goes to `%TEMP%`. The root is `build\tmp` relative to the working
directory, or `--stage-root`.

The path is fixed so an interrupted run is reclaimed instead of accumulating,
and a fixed path needs an ownership rule. Each copy carries a
`.motifpreview-owner` file holding the owning PID:

| State | What happens |
|---|---|
| Marker present, PID alive | Never touched. The tool uses `motifpreview-2` instead. |
| Marker present, PID gone | Stale, so it is removed and reused. |
| No marker at all | Not ours, so it is left alone and another name is used. |

### Example

```bat
:: see a motif while the install stays untouched
motifpreview run install install\data\system.def -nosound
```

Path arguments go straight to the process, never through a shell, so a game
folder with spaces works.

## `motifui` — edit in a browser

```text
motifui --motif <system.def> [--game <dir>] [--stage-root <dir>] [--port <n>] [--open]
```

```bat
build\mingw-sdl2\motifui.exe --motif install\data\system.def --game install --open
```

```
motifui: pid 24216
motifui: editing install\data\system.def
motifui: http://127.0.0.1:6700/?token=91de02...
```

The page has three tabs — **Main menu**, **Character select**, **Stage select** —
built from the keys the loaders actually read (`load_title_info` in
`src/motif.c`, `Select_LoadLayout` in `src/select.c`), not from guesses. A key
the engine ignores is not offered.

**Review changes** shows the exact line diff and writes nothing. **Apply to
system.def** writes it and keeps the `.bak`. **Preview in engine** stages the
*unsaved* edits into a copy and starts the engine there, so a half-finished edit
can be looked at without touching the real file.

The stage label is drawn by the engine itself (`Stage 3: name` /
`Stage: Random`), so the Stage select tab exposes its position, fonts and
sounds — not a prefix setting that does not exist.

### Security model

Local-only by construction:

- binds `127.0.0.1` only, never `0.0.0.0`;
- every API request needs the per-run token printed in the URL, so another tab
  on the same machine cannot drive edits;
- a non-loopback `Host` header is refused (the DNS-rebinding case the token
  alone does not cover);
- writes are limited to keys the schema names, and a value is checked against
  its kind first — `menu.pos = abc` is refused rather than saved, because the
  engine would read it as `0,0` and the motif would jump to the corner;
- `review` is a dry run; `apply` requires a fresh `sha256`;
- the page is embedded in the binary, so the helper cannot be pointed at a
  different page by a stray file.

There is no authentication beyond the token. Anything running as the same user
can drive the service; that is a deliberate trade for a local tool.

### Endpoints

| Endpoint | Purpose |
|---|---|
| `GET /` | The page. |
| `GET /api/motif` | Schema plus the file's `sha256`. |
| `POST /api/review` | The diff a change set would produce; writes nothing. |
| `POST /api/apply` | Apply a change set, with the `sha256` it was reviewed against. |
| `POST /api/preview` | Stage the change set into a copy and start the engine. |

## Debug builds: errors go to `mugen.log`

Debug builds no longer block on the error dialog. `Error_Exit` and
`CmdLine_Help` write the same text to `mugen.log` and skip the dialog.

The reason is practical: a debug build is the one that runs under a harness, a
batch script or a scripted repro, and there is nobody to press OK. Any start-up
error hung the process instead of finishing with a status and a log.

```bat
build\mingw-sdl2-debug\mugen-win32-debug.exe -nosound -r missingdir\system.def
type mugen.log
```

```
  Load system file system.def...Error dialog skipped (debug build); see mugen.log.

Error detected.

Can't open data/missingdir/system.def
Error loading system data: data/missingdir/system.def
```

It exits `1` immediately. Release builds keep the original dialog, and the test
harness asserts both halves.

## Limitations

- **No live apply.** A preview restarts the engine. Changing a grid's `rows` or
  `columns` reshapes a layout the engine allocates at load; there is no safe
  in-place equivalent here, so the tool does not pretend otherwise.
- **`select.def` is read-only in the UI.** Browsing characters and stages works;
  editing the roster does not.
- **The editor is not a screenpack designer.** No background-layer editing, no
  sprite picking, no drag-to-position. It edits values the loaders read.
- **Release behaviour is unchanged** apart from nothing — the debug error path
  is compiled only into debug builds and still calls `exit(1)`.
- **Third-party screen packs are not covered by the tests.** Only the shipped
  `data/` motif and synthetic fixtures are exercised, and that is exactly the
  case most likely to expose an unexpected key or asset layout.

## Where things live

| Path | What |
|---|---|
| `tools/motifedit.c` | The surgical INI editor. |
| `tools/motifpreview.c` | The throwaway-tree preview runner. |
| `tools/motifui.c` | The local HTTP helper. |
| `tools/motifui.html` | The page (embedded into the helper at build time). |
| `tools/embed_motifui.ps1` | Turns the page into a C string literal. |
| `tools/test_motif_editor.ps1` | The harness (`make check-motif`). |
| `src/error.c`, `src/cmdline.c` | The `#ifdef MUGEN_DEBUG` error path. |
| `build\tmp\motifpreview\` | A live or abandoned preview copy. |
| `build\motif-test\` | The harness's binaries and fixtures. |
