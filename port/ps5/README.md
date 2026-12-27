# MUGEN Unleashed on PS5

This port targets the MUGEN title screen and one DualSense. It uses the desktop
renderer through the PS5 SDL2 bridge in an OpenGL Compatibility context.
The audio-enabled build uses the native PS5 SDL2 audio driver.

## Building

This workflow was verified on x86-64 Ubuntu 22.04 under WSL2. Build in the
WSL filesystem and copy the finished ZIP to Windows for deployment. If you
stage an existing Windows checkout, include any local source changes you
intend to build. The `mugen/` game tree is supplied separately.

### Prepare the toolchain

- Install Git, Make, CMake, Ninja, GCC/binutils, Bison, Flex, Python 3.12+
  and the Python/Meson dependencies from the [PS5 OpenGL build guide](https://github.com/BlackBearRevived/ps5-opengl/blob/main/docs/building.md).
- Use Clang/LLD **18.1.8** for the native app wrapper and the **21.1.8**
  toolchain selected by the public PS5 Payload SDK for the Mesa build.
  `clang-18`, `llvm-config-21`, and the active `python3` must be on `PATH`.
- Prepare the [native app boilerplate](https://github.com/BlackBearRevived/ps5-native-app-boilerplate)
  at commit `7d3b97577f7d2e05c150e01300f3d399f5a647c7`. Its setup installs
  the verified **PS5 Payload SDK v0.42**. The successful build used **PacBrew
  v0.40.2** for target SDL2_ttf, SDL2_mixer, libpng and zlib dependencies.
  The port's build script resolves those libraries from the template.

Adjust the checkout paths in this example to match your WSL workspace.

```bash
export PS5_OPENGL_REFERENCE="$HOME/src/ps5-opengl"
export PS5_NATIVE_APP_TEMPLATE="$HOME/src/ps5-native-app-boilerplate"
MUGEN_SOURCE="$HOME/src/mugen-unleashed"
SDL_SOURCE="$HOME/src/ps5-sdl2"

git -C "$PS5_NATIVE_APP_TEMPLATE" checkout 7d3b97577f7d2e05c150e01300f3d399f5a647c7
bash "$PS5_NATIVE_APP_TEMPLATE/tools/setup-native-dependencies.sh"
chmod +x "$PS5_NATIVE_APP_TEMPLATE/tooling/prospero-clang18"
export PS5_PAYLOAD_SDK="$PS5_NATIVE_APP_TEMPLATE/.deps/native/ps5-payload-sdk"
export LLVM_CONFIG=/usr/bin/llvm-config-21

make -C "$PS5_OPENGL_REFERENCE" source-fetch
make -C "$PS5_OPENGL_REFERENCE" sdk-gl46
export PS5_OPENGL_PREFIX="$PS5_OPENGL_REFERENCE/build/sdk/ps5-opengl-gl46"
(cd "$PS5_OPENGL_PREFIX" && sha256sum -c manifest.sha256)
```

### Build the SDL2 bridge and PPSA99141

Use the native SDL2 bridge from the same PS5 OpenGL checkout and pass it the
verified SDK prefix. The successful build used the PS5 SDL fork's SDL
**2.30.12** at `8c56053f13ca13a0c050de613706ff69eb615836`. The bridge
builder records the matched SDK and SDL inputs in `receipt.json`.
The included `sdl2-audio.patch` adds the native SDL2 `--audio` option
to the PS5 OpenGL checkout if it is absent. The patch was checked against
PS5 OpenGL commit `490f369`.

```bash
git clone --no-checkout https://github.com/ps5-payload-dev/SDL.git "$SDL_SOURCE"
git -C "$SDL_SOURCE" checkout 8c56053f13ca13a0c050de613706ff69eb615836

cd "$PS5_OPENGL_REFERENCE"
if ! python3 integration/SDL2/build.py --help | grep -q -- '--audio'; then
  git apply "$MUGEN_SOURCE/port/ps5/sdl2-audio.patch"
fi
mkdir -p build
SDL_BUILD="$(mktemp -d "$PS5_OPENGL_REFERENCE/build/mugen-sdl2.XXXXXX")"
rmdir "$SDL_BUILD"
python3 integration/SDL2/build.py native --audio \
  --sdl-source "$SDL_SOURCE" \
  --sdk-prefix "$PS5_OPENGL_PREFIX" \
  --payload-sdk "$PS5_PAYLOAD_SDK" \
  --compiler-wrapper "$PS5_NATIVE_APP_TEMPLATE/tooling/prospero-clang18" \
  --out "$SDL_BUILD"
export MUGEN_PS5_SDL="$SDL_BUILD/sdk"

cd "$MUGEN_SOURCE"
bash port/ps5/build.sh
```

Reuse the verified GL and SDL prefixes on subsequent MUGEN builds. Run
`port/ps5/build.sh` after changing the engine. It rebuilds the static
archive and packages it in a fresh app directory, so a change inside that
archive is picked up by the native link.

The script prints the app directory and `PPSA99141.zip` under
`build/ps5/app.*/dist/`. The native packager checks `eboot.bin` and
`sce_module/libc.prx`, and the Python wrapper checks the ZIP. To verify a
copy before uploading, set `APP_BUILD` to the `app.*` directory printed by
the build and run:

```bash
unzip -tq "$APP_BUILD/dist/PPSA99141.zip"
sha256sum "$APP_BUILD/dist/PPSA99141.zip"
"$APP_BUILD/build/host/ps5-native-tool" self --inspect \
  --file "$APP_BUILD/dist/PPSA99141/eboot.bin"
```

### Build an installable PKG

Install Pillow in the active WSL Python environment for the launcher icon.
The build resizes `res/mugen_logo.png` to the required 512×512
`sce_sys/icon0.png` for both the folder ZIP and the PKG. The PNG in the
source tree stays at its original resolution.

For PKG output, use the same checksum-pinned
[PS5 PkgKit wheel](https://github.com/BlackBearRevived/ps5-native-app-boilerplate/blob/main/docs/RELEASE_ZIP.md)
as the PS5 OpenGL showcase. With the build environment above active, run:

```bash
python3 -m pip install Pillow
python3 -m pip install --no-index --no-deps --require-hashes \
  'https://github.com/BlackBearRevived/ps5-pkgkit/releases/download/v0.3.0/ps5_pkgkit-0.3.0-py3-none-any.whl#sha256=71e087cb516503c3c47d255d7be665dfa4f9c858c8f47d78ad41b41f08c49759'
cd "$MUGEN_SOURCE"
make pkg
```

The target also builds the normal folder and ZIP. It prints the path to
`PPSA99141.pkg` under `build/ps5/app.*/dist/`, next to
`PPSA99141.pkg.sha256`. The target runs `ps5-pkgkit verify` and writes the
checksum after verification succeeds.

Use PS5Upload's **Install Package** workflow on a console already
configured to accept native homebrew PKGs. This build retains the
`PPSA99141` title ID shared by the folder installation. Keep a copy of your
game data separate when changing installation formats.

For a PKG installation, copy the full existing game tree to
`/data/mugen-unleashed/mugen/` so it contains `data/mugen.cfg`, `chars/`,
`stages/` and the other assets your screenpack uses. The title needs read
access to that directory. The startup code also supports the existing
folder layout beside `eboot.bin` and reads the PS5 graphics overlay from
the installed app. Neither archive bundles the game tree.

### Deploy and verify the successful workflow

1. Register the folder app as `PPSA99141` from `/data/homebrew/PPSA99141`.
   The package sets `downloadDataSize` to `256`. If the console previously
   registered a build with `64`, update `sce_sys/param.json` and register
   the folder again. Verify the registered metadata shows `256` before
   launching. The older reservation was rejected with `0x80a40087`.
2. For an update to an existing installation, close the title and compare
   the old and new package files. In the final test, only `eboot.bin`
   changed. Upload the changed executable, verify its checksum and execute
   permissions, and leave `/data/homebrew/PPSA99141/mugen/` in place.
3. Launch from the home screen for the title-menu check. For the one-round
   KFM hardware test, create `/data/mugen-unleashed/test-kfm.once` before
   launching. The app consumes that marker and starts an AI Quick VS match
   with `-s kfm.def`. Quick VS adds the `stages/` directory to the stage
   argument. This trigger does not require editing the game tree.
4. Retrieve both logs from the new timestamped directory under
   `/data/mugen-unleashed/logs/`. The verified KFM run logged `Stage loaded
   OK`, `Match loop init`, `Finishing match`, and `Successful program
   termination`. The runtime log recorded the shell exit request with
   status `0`. The console reported `SIGKILL` after that request and
   recorded no `SIGSYS` for that run. The KFM video layer was skipped
   because the PS5 build has no video-background decoder. The sprite
   background loaded, and sound remained disabled.

The title menu and one KFM round were verified on PS5-064, firmware **14.10**
with **ShadowMountPlus v1.17beta13b** and **PS5Upload 14.0.9**. The installed
`mugen.cfg`, `stages/kfm.def`, `stages/kfm.sff`, and `chars/kfm/kfm.def`
matched their pre-test checksums.

## Install and verify

This PKG workflow was verified on PS5-064 with firmware **14.10**,
**ShadowMountPlus v1.17beta13b**, and **PS5Upload 14.0.9**. Use a console
configured to install native homebrew PKGs. Put the verified
`PPSA99141.pkg` on the computer running the PS5Upload engine.

If you already have the folder app, keep its game data at
`/data/homebrew/PPSA99141/mugen/`. The installed PKG can read that path.
For a first install with no existing folder app, place your full game
tree at `/data/mugen-unleashed/mugen/`. The tree includes
`data/mugen.cfg`, `chars/`, `stages/`, and the fonts and screenpack
assets referenced by the config.

### Connect and check the installed title

Open PS5Upload and confirm its console helper is connected. If Codex has
no PS5Upload MCP entry, register the local desktop engine and open a new
Codex session.

```powershell
codex mcp add ps5upload --url "http://127.0.0.1:19113/mcp"
codex mcp get ps5upload
```

The examples use PS5-064 at `192.168.1.49`. Substitute your console's
address and the Windows paths on the PS5Upload engine's computer.

```text
consoles_list({})
consoles_status({"console":"192.168.1.49"})
processes_list({"console":"192.168.1.49"})
games_installed({"console":"192.168.1.49"})
```

Confirm PPSA99141 is closed before changing the installation. If you
already have a game tree, record CRC32 values for these four files. Use
your actual game-data root in the paths and repeat the same checks after
the test.

```text
files_hash({"console":"192.168.1.49","path":"/data/homebrew/PPSA99141/mugen/data/mugen.cfg","algo":"crc32"})
files_hash({"console":"192.168.1.49","path":"/data/homebrew/PPSA99141/mugen/stages/kfm.def","algo":"crc32"})
files_hash({"console":"192.168.1.49","path":"/data/homebrew/PPSA99141/mugen/stages/kfm.sff","algo":"crc32"})
files_hash({"console":"192.168.1.49","path":"/data/homebrew/PPSA99141/mugen/chars/kfm/kfm.def","algo":"crc32"})
```

### Unregister an existing folder app

The folder app and the PKG share title ID `PPSA99141`. If PS5Upload
reports `image_mounted` for the folder registration, back up its launcher
files outside the homebrew scan directory, then unregister the title.
Skip this step on a first install. Use a fresh backup directory and
create `/data/mugen-unleashed` first with `files_mkdir` if it is absent.

```text
files_mkdir({"console":"192.168.1.49","path":"/data/mugen-unleashed/folder-app-backup-PPSA99141-<timestamp>"})
files_move({"console":"192.168.1.49","from":"/data/homebrew/PPSA99141/eboot.bin","to":"/data/mugen-unleashed/folder-app-backup-PPSA99141-<timestamp>/eboot.bin","overwrite":false})
files_move({"console":"192.168.1.49","from":"/data/homebrew/PPSA99141/sce_sys/param.json","to":"/data/mugen-unleashed/folder-app-backup-PPSA99141-<timestamp>/param.json","overwrite":false})
```

Verify that both files reached the backup directory with `files_stat`
or compare their CRC32 values with the originals recorded before moving.
Leave `/data/homebrew/PPSA99141/mugen/` at its original path. Omit
`delete_source` from the unregister call to preserve the source folder.

```text
games_unregister({"console":"192.168.1.49","title_id":"PPSA99141"})
games_installed({"console":"192.168.1.49"})
```

Check for `ok: true` and `still_present: false` and confirm the old
folder registration is gone before installing.

### Install the PKG and verify the icon

```text
install_preflight({"console":"192.168.1.49","content_id":"UP9000-PPSA99141_00-MUGENUNLEASHED01","package_type":"PS5GD"})
install_pkg({"console":"192.168.1.49","source_type":"host_file","source":"C:\\PS5Builds\\PPSA99141.pkg","title_id":"PPSA99141","content_id":"UP9000-PPSA99141_00-MUGENUNLEASHED01","category":"gd","allow_destructive_reinstall":false})
install_wait({"job":"<install job id>","timeout_s":8})
games_installed({"console":"192.168.1.49"})
```

For the folder-to-PKG conversion, preflight should show
`state: "not_installed"`. Repeat `install_wait` until `finished` is
true and check `install.phase: "done"`, `install.verdict: "installed"`,
and `install.metrics.sony_rc: 0`. The installed title should report
`origin: "pkg"`.

Download the registered icon from the console and wait for the download
job to finish. Compare it with `sce_sys/icon0.png` in the app output
directory from the same build. The staged icon is the 512×512 version
generated from `res/mugen_logo.png`.

```text
files_download({"console":"192.168.1.49","src_path":"/user/appmeta/PPSA99141/icon0.png","dest_dir":"C:\\PS5Logs\\PPSA99141\\icon","kind":"file"})
jobs_wait({"job_id":"<icon download job id>","timeout_s":8})
```

```powershell
Get-FileHash -Algorithm SHA256 -LiteralPath @(
    'C:\PS5Builds\PPSA99141\sce_sys\icon0.png'
    'C:\PS5Logs\PPSA99141\icon\icon0.png'
)
```

The two SHA-256 values matched on PS5-064.

### Run one KFM Quick VS round

Confirm the installed game tree has `mugen/stages/kfm.def`,
`mugen/stages/kfm.sff`, and `mugen/chars/kfm/kfm.def`. List the existing
run directories first so you can identify the new one. On a fresh install,
create `/data/mugen-unleashed` if it is absent with
`files_mkdir({"console":"192.168.1.49","path":"/data/mugen-unleashed"})`. Create
the marker exclusively, verify it with `files_stat`, and issue exactly
one launch request.

```text
files_list({"console":"192.168.1.49","path":"/data/mugen-unleashed/logs"})
files_write({"console":"192.168.1.49","path":"/data/mugen-unleashed/test-kfm.once","text":"Single KFM match validation","create_only":true})
files_stat({"console":"192.168.1.49","path":"/data/mugen-unleashed/test-kfm.once"})
games_launch({"console":"192.168.1.49","title_id":"PPSA99141"})
```

The app consumes the marker and starts one AI-versus-AI round with
`-p1 kfm -p2 kfm -p1.ai 1 -p2.ai 1 -s kfm.def -rounds 1`. Quick VS adds
the `stages/` prefix. No controller input is needed. Use
`processes_list` to follow PPSA99141 and `files_list` to identify the new
timestamped log directory. A successful launch response means that the
console accepted the request. Wait for the process to disappear before
collecting final logs. The recorded run took about three minutes including
startup and shutdown.

### Retrieve and verify the final logs

Replace `<run>` with the new timestamped directory name and choose a new
local log folder on the engine's computer. Submit the two downloads and
check each job separately. Repeat each wait until `finished` is true and
verify `job.status` is `done`.

```text
files_download({"console":"192.168.1.49","src_path":"/data/mugen-unleashed/logs/<run>/mugen.log","dest_dir":"C:\\PS5Logs\\PPSA99141\\final","kind":"file"})
files_download({"console":"192.168.1.49","src_path":"/data/mugen-unleashed/logs/<run>/mugen-runtime.log","dest_dir":"C:\\PS5Logs\\PPSA99141\\final","kind":"file"})
jobs_wait({"job_id":"<mugen.log download job_id>","timeout_s":8})
jobs_wait({"job_id":"<mugen-runtime.log download job_id>","timeout_s":8})
```

- Match each local file size to `files_stat` on the corresponding console
  file. To verify contents, compare with `files_read` or compare CRC32
  values using `files_hash`. A single `files_read` returns up to 256 KiB.
- Look for `Stage loaded OK`, `Match loop init`, `Finishing match`, and
  `Successful program termination` in `mugen.log`. The runtime log
  should record `MUGEN PS5: asking the shell to exit (status 0)`.
- Use the launch PID to match the exit in `/data/ps5upload/stderr.log`
  and, when available, `/data/shadowmount/debug.log`. For the verified
  PKG run, the app requested exit with status `0`, ShadowMountPlus
  recorded the process exit, and the captured diagnostics showed no
  `SIGSYS`.
- Recheck the four game-data CRC32 values from before deployment. The
  verified run preserved all four. The test marker was consumed, so the
  next regular launch can open the title menu. If launch failed before the
  app consumed a marker you created, remove only that marker before a
  regular launch.

The KFM test skips the video background layer because the PS5 build has no
video-background decoder. Its sprite background remains in use. For audio validation, check the mixer driver, sound-effect startup, and background-music playback in the log.

### Diagnose loading time

Starting with v01.004.000, look for `[ps5-load]` in `mugen-runtime.log` for OpenGL
startup, stage backgrounds, and each character sprite archive. The
`[ps5-asset-io]` lines still report file access separately.

- `cpu_decode_ms` measures the pixel decoder calls. A streamed PCX can
  also read bytes within the decoder.
- `texture_upload_ms` measures time inside the GL upload calls, and
  `texture_allocate_ms` measures allocations without pixel data.
- `readback_ms` includes synchronous readback and any wait inside it.
  `gpu_finish_ms` is the separate completion wait after the phase's
  `work_ms`. It includes outstanding GL work in the current context.
- Startup also reports window, context, GL entry-point loading,
  calibration, and shaders. Calibration includes its readbacks and
  uploads, so those columns overlap.

The completion boundary follows the [core33-cubes profile](https://github.com/BlackBearRevived/ps5-opengl/blob/main/examples/core33-cubes/profile.h).
MUGEN adds one such wait per profiled phase with a current GL context.

### PS5-064 startup timings

The measurements are from one KFM Quick VS launch per version on
PS5-064, firmware **14.10**, at 1920×1080 with native SDL2 audio enabled.
The OpenGL startup row is `work_ms` from `[ps5-load]` before the
end-of-phase GPU wait.

| Startup phase | v01.004.000 | v01.005.000 | Reduction |
| --- | ---: | ---: | ---: |
| OpenGL startup | 19.91 s | 9.47 s | 52.4% |
| Shader setup | 12.96 s | 3.92 s | 69.7% |
| Calibration | 6.66 s | 5.23 s | 21.5% |
| Synchronous readback | 1.64 s | 0.40 s | 75.6% |
| Startup readback calls | 261 | 6 | 97.7% |

The v01.005.000 palette probe checked all 256 indices in one readback.
The individual probes remain available as a fallback. The six common
2D shader programs link at startup, and perspective variants link on
first use. The readback row overlaps with calibration.

Both packages completed one KFM round and requested exit with status
`0`. Eight checked files in the external `mugen/` tree matched their
pre-test checksums in both runs.

### Log locations when persistent storage is unavailable

When the launcher provides writable `/data`, logs persist under
`/data/mugen-unleashed/logs/<UTC timestamp>-<counter>/` after the app exits.
The app also writes the sandbox engine log and copies ordinary runtime
stdio messages to `/download0` while that mount is available. If `/data` is
unavailable, check `/mnt/sandbox` for the active PPSA99141 sandbox and
retrieve both files from its `download0` directory while the app is still
running. The sandbox can disappear at exit. Failures before the runtime
initializes may leave neither application log.
