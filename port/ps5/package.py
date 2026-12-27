#!/usr/bin/env python3
"""Package the native MUGEN PS5 folder app and optionally an installable PKG."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import zipfile


def replace_once(path, old, new):
    text = path.read_text()
    if text.count(old) != 1:
        raise SystemExit(f"Unexpected native boilerplate layout in {path}")
    path.write_text(text.replace(old, new))


def prepare_icon(destination):
    try:
        from PIL import Image
    except ImportError as error:
        raise SystemExit("Install Pillow in the PS5 build environment to render icon0.png.") from error

    source = Path(__file__).resolve().parents[2] / "res" / "mugen_logo.png"
    with Image.open(source) as logo:
        if logo.format != "PNG" or logo.width != logo.height:
            raise SystemExit(f"Expected a square PNG app logo: {source}")
        logo.convert("RGB").resize((512, 512), Image.Resampling.LANCZOS).save(destination)


def build_pkg(folder, pkgkit):
    package = folder.with_suffix(".pkg")
    candidate = folder.with_name(f".{folder.name}.building.pkg")
    try:
        # Keep the standard block layout without spending build time on compression.
        subprocess.run([pkgkit, "build", str(folder), "-o", str(candidate),
                        "--level", "stored"], check=True)
        subprocess.run([pkgkit, "verify", str(candidate)], check=True)
        with candidate.open("rb") as data:
            checksum = hashlib.file_digest(data, "sha256").hexdigest()
        candidate.replace(package)
    finally:
        candidate.unlink(missing_ok=True)
    package.with_suffix(".pkg.sha256").write_text(f"{checksum}  {package.name}\n")
    print(f"Verified installable homebrew PKG: {package}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("reference", "template", "gl", "sdl", "engine", "out"):
        parser.add_argument(f"--{name}", type=Path, required=True)
    parser.add_argument("--pkg", action="store_true", help="also build an installable homebrew PKG")
    args = parser.parse_args()
    pkgkit = shutil.which("ps5-pkgkit") if args.pkg else None
    if args.pkg and pkgkit is None:
        parser.error("--pkg requires ps5-pkgkit on PATH")
    reference, template, gl, sdl, engine, out = (
        getattr(args, name).resolve()
        for name in ("reference", "template", "gl", "sdl", "engine", "out")
    )
    out.mkdir(parents=True)
    for directory in ("runtime", "sce_sys", "tooling", "tools", ".deps/native"):
        shutil.copytree(template / directory, out / directory)
    for directory in ("assets", "src", "vendor"):
        (out / directory).mkdir()
    shutil.copy2(Path(__file__).with_name("mugen.ps5.cfg"), out / "assets")
    for name in ("pic0.dds", "pic1.dds", "snd0.at9"):
        (out / "sce_sys" / name).unlink(missing_ok=True)
    prepare_icon(out / "sce_sys/icon0.png")
    native = reference / "native-app"
    for name in ("runtime_shims.c", "app_heap.c"):
        shutil.copy2(native / name, out / "src")
    shims = out / "src/runtime_shims.c"
    shims_text = shims.read_text()
    begin = shims_text.index("__attribute__((constructor))")
    end = shims_text.index("__attribute__((noreturn))", begin)
    exit_end = shims_text.index("__attribute__((noreturn)) void __assert", end)
    shims.write_text(shims_text[:begin] + """extern void MugenPs5_InitDiagnostics(void);

__attribute__((constructor)) static void mugen_ps5_open_logs(void) {
  MugenPs5_InitDiagnostics();
}

""" + shims_text[exit_end:])
    tooling = out / "tooling/native"
    crt = tooling / "app_crt.cpp"
    replace_once(crt, '    void _init_env(void *process_parameters);',
                 '    void _init_env(void *process_parameters);\n'
                 '    void MugenPs5_StartupStage(const char *stage);')
    replace_once(crt, '    _init();\n    const int status',
                 '    MugenPs5_StartupStage("CRT initialized");\n'
                 '    _init();\n'
                 '    MugenPs5_StartupStage("constructors completed");\n'
                 '    const int status')
    shutil.copy2(tooling / "ps5-pie.ld", tooling / "ps5-pie-base.ld")
    for name in ("ps5-pie.ld", "app-symbols.map"):
        shutil.copy2(native / name, tooling)
    replace_once(
        tooling / "sce_module_writer.cpp",
        "write_u64(result.data, result.heap_size, std::numeric_limits<std::uint64_t>::max());",
        "write_u64(result.data, result.heap_size, 0x10000000ULL);",
    )
    # The RELRO segment begins at the first RELRO section, which may precede the GOT.
    replace_once(tooling / "sce_module_writer.cpp",
                 '    std::uint64_t relro_content_end = 0;',
                 '    std::uint64_t relro_content_end = 0;\n    std::uint64_t relro_file = 0;')
    replace_once(tooling / "sce_module_writer.cpp",
                 '            relro_start = std::min(relro_start, input.address);',
                 '            if (input.address < relro_start)\n            {\n                relro_start = input.address;\n                relro_file = input.file_offset;\n            }')
    replace_once(tooling / "sce_module_writer.cpp",
                 '    const std::uint64_t relro_file = got.file_offset;\n',
                 '')
    replace_once(tooling / "sce_module_writer.cpp",
                 '    for (std::size_t i = 0; i < headers.size(); ++i)\n        write_program_header(output, i, headers[i]);\n\n    const auto build_id',
                 '    for (std::size_t i = 0; i < headers.size(); ++i)\n    {\n        const auto &header = headers[i];\n        if (header.type == kProgramLoad)\n            require(header.offset % kPage == header.address % kPage,\n                    "PS5 load segment file offset and address are not page-congruent");\n        write_program_header(output, i, header);\n    }\n\n    const auto build_id')
    script = out / "tools/build.sh"
    wrappers = ("malloc calloc realloc free posix_memalign malloc_usable_size "
                "fopen fread fgets fseek open stat access opendir unlink remove rename mkdir fork link exit _exit "
                "vfprintf fprintf vprintf printf fputs fputc putchar puts fwrite")
    wrap_flags = " ".join(f"--wrap={symbol}" for symbol in wrappers.split())
    replace_once(script, "--eh-frame-hdr ", f"--eh-frame-hdr {wrap_flags} ")
    # Do not alter the SDK files. The template verifies the installed SDK.
    replace_once(
        script,
        'ninja_edge LINK "$build/llvm-pie.elf"',
        """title_stubs=()
for stub in "$sdk_root"/target/lib/*.so; do
    [[ ${stub##*/} != libkernel_sys.so ]] || continue
    title_stubs+=("$stub")
done
ninja_edge LINK "$build/llvm-pie.elf" """.rstrip(),
    )
    replace_once(script, '--as-needed "$sdk_root"/target/lib/*.so',
                 '--as-needed "${title_stubs[@]}"')
    sdk = out / ".deps/native/ps5-payload-sdk"
    sdk_lib = sdk / "target/lib"
    for name in ("libSceAgc.so", "libSceAgcDriver.so"):
        shutil.copy2(gl / "lib" / name, sdk_lib)

    param = json.loads((native / "param.json").read_text())
    title = "PPSA99141"
    param.update(titleId=title, contentId="UP9000-PPSA99141_00-MUGENUNLEASHED01",
                 conceptId="99141")
    param["contentVersion"] = "01.005.000"
    param["localizedParameters"]["en-US"]["titleName"] = "MUGEN Unleashed"
    (out / "sce_sys/param.json").write_text(json.dumps(param, indent=2) + "\n")

    pacbrew = template / "tools/setup-pacbrew-dependencies.sh"
    deps = json.loads(subprocess.check_output(
        ["bash", pacbrew, "--resolve", "SDL2_ttf", "SDL2_mixer", "libpng", "zlib"],
        text=True,
    ))
    ports_lib = Path(deps["root"]) / "user/homebrew/lib"
    resource = Path(subprocess.check_output(
        ["clang-18", "--print-resource-dir"], text=True).strip())
    libraries = [engine, sdl / "lib/libSDL2.a", gl / "lib/libPS5OpenGLCore33.a"]
    named = {flag[2:] for flag in deps["libs"] if flag.startswith("-l")}
    for name in sorted(named - {"SDL2", "SDL2main", "c", "m", "pthread"}):
        library = ports_lib / f"lib{name}.a"
        if library.is_file():
            libraries.append(library)
        elif not (sdk_lib / f"lib{name}.so").is_file():
            raise SystemExit(f"Missing PS5 archive or SDK import: {name}")
        # The template links SDK stubs with --as-needed after the archive
        # group. Listing them here forces unused modules into the title.
    libraries += [sdk_lib / name for name in ("libunwind.a", "libc++abi.a", "libc++.a")]
    libraries.append(resource / "lib/linux/libclang_rt.builtins-x86_64.a")
    if any(not library.is_file() for library in libraries):
        raise SystemExit("Missing one or more native link inputs")
    (out / "vendor/mugen.a").write_text(
        f'SEARCH_DIR("{sdk_lib}")\nSEARCH_DIR("{gl / "lib"}")\n'
        'EXTERN(main)\nGROUP (\n'
        + "".join(f'  "{library}"\n' for library in libraries) + ")\n"
    )
    env = os.environ.copy()
    env.update(PS5_PAYLOAD_SDK=str(sdk), APP_STATIC_ARCHIVES="vendor/mugen.a",
               USE_CCACHE="0")
    subprocess.run(["bash", script, "Folder"], cwd=out, env=env, check=True)
    folder = out / "dist" / title
    for name in ("eboot.bin", "sce_module/libc.prx", "sce_sys/param.json", "assets/mugen.ps5.cfg"):
        if (folder / name).stat().st_size == 0:
            raise SystemExit(f"Empty package file: {name}")
    with zipfile.ZipFile(folder.with_suffix(".zip")) as archive:
        if archive.testzip() is not None:
            raise SystemExit("ZIP integrity check failed")
    print(f"Verified package: {folder}")
    if pkgkit is not None:
        build_pkg(folder, pkgkit)


if __name__ == "__main__":
    main()
