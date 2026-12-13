# Asset tools

| Tool | Use it to |
|---|---|
| [`sndcli`](#sndcli--compress-sound-banks) | Convert entries in `.snd` banks to Ogg Vorbis when the savings are large enough. |
| [`sffcli`](#sffcli--inspect-export-or-convert-sprites) | List sprites and palettes, export PNGs, or write a new SFF archive. |
| [`validate`](#validate--check-game-pack-paths) | Find missing or nonportable asset paths in a game pack and repair supported path spellings. |

## Build

Build all three tools without building the engine, fetching game data or
building FFmpeg:

```sh
./build.sh --tools
```

```powershell
.\build.ps1 --tools             # both Win32 and Win64
.\build.ps1 --tools --build64   # Win64 only
```

The scripts put the tools in the selected target's normal build directory
(or its `-debug` variant with `--debug`); they do not copy them to `install/`.
`sndcli` requires CMake 3.15+ and Ninja (bundled in the Windows devkits;
install `cmake` and `ninja-build` on Debian/Ubuntu). It statically links the
vendored libsndfile, libogg and libvorbis. No audio SDK, system libsndfile
package or `sndfile.dll` is required. This build enables Ogg Vorbis, not the
optional MPEG, FLAC or Opus codecs.

To build individual tools instead, use the compiler and shell for your
[build platform](BUILDING.md):

```sh
make BUILD=build/asset-tools sffcli validate
```

`BUILD=` keeps these binaries in a known directory; omit it to use the normal
target build directory. Neither tool links the engine or SDL. `sffcli` builds
with the repository's bundled LZ4 source. The examples use shell syntax and
Linux executable names; append `.exe` on Windows.

To build only the sound converter, with CMake and Ninja on `PATH`:

```sh
make BUILD=build/asset-tools sndcli
```

The CMake build tree is under `BUILD/sndcli-build/`. If distributing a
statically linked `sndcli` binary, comply with libsndfile's LGPL terms,
including the applicable source and relinking requirements. See the
[vendored dependency notices](../third_party/README.md).

## `sndcli` — compress sound banks

```text
sndcli DIRECTORY [-t RATIO] [-r] [-i]
```

Pass a **directory**, not an individual file. With no arguments, the tool
prints its usage. By default it scans only that directory for filenames ending
in lowercase `.snd`.

| Option | Effect |
|---|---|
| `-t RATIO` | Maximum accepted **encoded size ÷ original size** for an entry. The default `0.30` accepts an Ogg entry only if it is at most 30% of the original size (at least 70% saved). Use a decimal fraction, not a percent. `0.50` is less strict than `0.30`. |
| `-r` | Also scan subdirectories. Dot-prefixed entries are skipped. |
| `-i` | Print sizes and the conversion decision for each sound by group and number. Without it, the tool still reports totals for each bank it writes. |

Try one bank on a copy before converting a whole pack:

```sh
mkdir -p build/asset-tools/sounds
cp install/chars/kfm/kfm.snd build/asset-tools/sounds/
(cd build/asset-tools && ./sndcli sounds -t 0.50 -i)
# To scan the character tree of a copied pack:
# (cd build/asset-tools && ./sndcli /path/to/copied-pack/chars -r -t 0.30)
```

The converter checks the SND record chain and writes `opt.kfm.snd` beside
`kfm.snd` without modifying the source. It skips inputs beginning with `opt.`
or the legacy `z.` prefix and refuses to overwrite an existing destination.
Existing `z.*.snd` banks are not renamed. Group and sound numbers
stay the same. Entries that cannot be encoded or do not meet the threshold keep
their original bytes, so a result may contain both WAV and Ogg, or no Ogg at
all. Vorbis is **lossy**; compare sound quality as well as size. The encoder
uses `tmp_convert.ogg` in the shell's current directory. Run it from a writable
scratch directory, and don't run two copies from the same directory at once.

To use the new bank, update the relevant DEF reference (for a character,
`[Files] sound = opt.kfm.snd`). Neither `opt.` nor `z.` selects the bank
implicitly. Keep the WAV-based original for players using the original
M.U.G.E.N; the converted bank is intended for mugen-unleashed builds with
Vorbis playback. Test the sounds in game before shipping. Check the console
for errors and confirm the output exists: the scan can return `0` even when an
individual bank fails.

## `sffcli` — inspect, export, or convert sprites

```text
sffcli INPUT
sffcli --export INPUT
sffcli --optimize [--format lz4|lz5|rle8] [--allow-larger] INPUT
sffcli --atlas [--allow-larger] INPUT
```

| Command | Result |
|---|---|
| `sffcli kfm.sff` | Print the SFF version, sprite IDs, dimensions, axes, formats, links, palette data and, for SFF 3.00, atlas page information. Writes nothing. |
| `sffcli --export kfm.sff` | Write one RGBA PNG per sprite to a new `kfm/` directory beside the archive. Filenames are `group_number.png`; duplicates also get the sprite record index. These PNGs use the archive's palettes, not external ACT files, and aren't a replacement for the SFF's positioning and link metadata. |
| `sffcli --optimize kfm.sff` | Repack as SFF 2.01 in `opt.kfm.sff` beside the source. This does not change the DEF. |
| `sffcli --atlas kfm.sff` | Convert to SFF 3.00 in `atlas.kfm.sff` beside the source. The engine can prefer a valid atlas sibling when the DEF still names `kfm.sff`. Remove or regenerate the atlas after editing the original; the engine does not compare modification times. See [SFF 3.00 sprite atlases](SFFv3.md). |

Inspection and export accept SFF 1.01, 2.00, 2.01, and 3.00. Optimization and
atlas creation take legacy input (1.01, 2.00, or 2.01). The write modes require
a new destination; they do not replace an existing file or export directory.
Run without arguments or with `--help` for usage.

`--optimize` defaults to `--format lz4`. LZ4 (sprite format 13) and SFF 3.00
require mugen-unleashed support; do not ship them as drop-in replacements for
the original engine. `rle8` and `lz5` are for indexed sprites; `lz5` also
requires every index in the sprite to be in `0..31`. If the selected codec
can't beat the decoded raw size for a sprite, the tool writes raw data.
Both `--optimize` and `--atlas` warn and skip the result if the converted
archive is larger than the source. Equal-size results are kept. Use
`--allow-larger` if you want the converted archive anyway. Skips are not
errors; directory mode counts them separately. External ACT palettes still
need their DEF references.

For legacy indexed RLE8, RLE5 and LZ5, the tool also accepts a decoded-length
prefix expressed in bits. It checks the actual decode against the sprite
dimensions and writes a normal byte-length prefix for compressed output. If an
SFF v1 archive has a negative sprite group or number, `--optimize` warns
and skips it rather than renumbering it: use `--atlas` to preserve the
signed ID. The tool also warns when a conversion changes ID signedness
without changing the numeric values (SFF v1 to v2 or v2 to v3).

```sh
mkdir -p build/asset-tools/sprites
cp install/chars/kfm/kfm.sff build/asset-tools/sprites/
./build/asset-tools/sffcli build/asset-tools/sprites/kfm.sff
./build/asset-tools/sffcli --export build/asset-tools/sprites/kfm.sff
./build/asset-tools/sffcli --optimize --format rle8 build/asset-tools/sprites/kfm.sff
./build/asset-tools/sffcli --atlas build/asset-tools/sprites/kfm.sff
./build/asset-tools/sffcli build/asset-tools/sprites/atlas.kfm.sff
```

Pass a directory instead of a file to process all `.sff` archives under it
recursively, with progress and a summary. In directory mode, `--optimize`
skips inputs named `opt.*`, `--atlas` skips `atlas.*`, and `--export` skips
inputs whose export directory already exists. The prefix checks apply to
**inputs**: an original `foo.sff` with an existing `opt.foo.sff` still hits
the no-overwrite error when optimized again. Test batch conversions on copies,
especially atlasing, because placing an atlas beside an original can change
what the engine loads.

Exit status: `0` success (including help, or a directory with no matching
files), `1` processing failure, `2` invalid usage.

## `validate` — check game pack paths

Run it from the **game root** containing `data/` and `chars/`. It does not take
a game directory as a positional argument. From the repository root,
`validate-run` builds the tool and runs it from `VALIDATE_DIR`:

```sh
make BUILD=build/asset-tools validate-run VALIDATE_DIR=install
```

Or invoke the standalone tool directly, for example from a sibling `install/` directory:

```sh
cd install
../build/asset-tools/validate --quiet --out path-check.txt
# On a working copy, after reviewing the first report:
../build/asset-tools/validate --fix --out path-repair.txt
```

| Option | Effect |
|---|---|
| *(none)* | Report only. Write `validationYYYYMMDD_HHMMSS.txt` in the game root; do not edit asset references. |
| `--quiet` | Omit routine successful asset entries from the report; findings and totals remain. |
| `--out FILE` | Use this report path instead. Relative paths are based on the game root. An existing report at this path is overwritten. |
| `--fix` | Correct supported case and separator mismatches where the target file exists. Rewrites the path value without reformatting the DEF, preserving comments and line endings. Saves the previous file as `name.def.bak`, replacing a backup of the same name if present. |
| `-h`, `--help` / `-V`, `--version` | Print usage or version, respectively. |

The checker follows the configured motif, its system and fight assets, and the
roster named by the motif's `[Files] select` entry. It checks roster character
and stage DEF references, known file keys in listed character DEFs (including
external palettes), and `[BGDef] spr` in referenced stages. It does not check
every installed character, parse scripts, or decode asset banks.

For recognized sound and sprite references, `validate` also reports nearby
`opt.<name>.snd`, legacy `z.<name>.snd`, or `opt.<name>.sff` as
**`[CONVERTED SIBLING]`** entries. The report counts references with converted
siblings, not unique files, even if both sound variants exist. These findings
are informational even with `--fix`: the tool does not switch references to
converted banks or use them to satisfy a missing original. If the DEF names a
converted bank explicitly, `validate` checks that path normally.

- **`[CASE]`**: a match exists on disk with different capitalization. A
  case-insensitive Windows scan can miss this; check on the case-sensitive
  filesystem where the pack will run.
- **`[BACKSLASH]`**: a matched path uses Windows separators. Prefer `/` for
  portable packs.
- **`[NOT FOUND]`**: check whether the asset is missing or the reference is
  wrong. `--fix` cannot restore an absent file. Correct the `motif` and
  `[Files] select` paths by hand if needed, then re-run the checker.

Exit status: `0` no problems remain, `1` problems found (or left after `--fix`),
`2` invalid usage or failure to open the report. A clean report does not replace
a game launch.
