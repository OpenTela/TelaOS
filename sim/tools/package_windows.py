#!/usr/bin/env python3
"""Build a relocatable Windows simulator ZIP from an existing MinGW build."""

import argparse
import ctypes
import filecmp
import os
import re
import shutil
import subprocess
import tempfile
import zipfile
from fnmatch import fnmatchcase
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
EXECUTABLE = "telaos_sim.exe"
IMAGE_IMPORT = re.compile(r"DLL Name:\s+([^\s]+)", re.IGNORECASE)
RUNTIME_LICENSES = {
    "libboost_*.dll": "boost-libs",
    "libbrotli*.dll": "brotli",
    "libcurl-*.dll": "curl",
    "libcrypto-*.dll": "openssl",
    "libssl-*.dll": "openssl",
    "libintl-*.dll": "gettext-runtime",
    "libidn2-*.dll": "libidn2",
    "libnghttp2-*.dll": "nghttp2",
    "libnghttp3-*.dll": "nghttp3",
    "libngtcp2*.dll": "ngtcp2",
    "libpsl-*.dll": "libpsl",
    "libssh2-*.dll": "libssh2",
    "libunistring-*.dll": "libunistring",
    "libzstd*.dll": "zstd",
    "libgcc_s_*.dll": "libgcc",
    "libiconv-*.dll": "libiconv",
    "libmbed*.dll": "mbedtls",
    "libpng*.dll": "libpng",
    "libstdc++-*.dll": "libstdc++",
    "libwinpthread-*.dll": "libwinpthread",
    "sdl2.dll": "sdl2-compat",
    "sdl3.dll": "SDL3",
    "zlib1.dll": "zlib",
}


def system_directory():
    buffer = ctypes.create_unicode_buffer(32768)
    length = ctypes.windll.kernel32.GetSystemDirectoryW(buffer, len(buffer))
    if not 0 < length < len(buffer):
        raise RuntimeError("Cannot locate the Windows system directory")
    return Path(buffer.value)


def imports(image, objdump):
    output = subprocess.check_output(
        [objdump, "-p", image.name], cwd=image.parent, encoding="utf-8", errors="replace"
    )
    names = set(IMAGE_IMPORT.findall(output))
    if image.name.casefold() == "sdl2.dll" and b"sdl3.dll\0" in image.read_bytes().lower():
        # sdl2-compat loads SDL3 with LoadLibrary, so PE imports omit this edge.
        names.add("SDL3.dll")
    return names


def runtime_dlls(executable, runtime_bins, system, objdump):
    bundled = {}
    pending = [executable]
    while pending:
        image = pending.pop()
        for name in sorted(imports(image, objdump), key=lambda name: (name.casefold(), name)):
            key = name.casefold()
            if key in bundled or key.startswith(("api-ms-win-", "ext-ms-win-")):
                continue
            if (system / name).is_file():
                continue
            for directory in runtime_bins:
                library = directory / name
                if library.is_file():
                    bundled[key] = library
                    pending.append(library)
                    break
            else:
                raise RuntimeError(f"Missing runtime DLL {name} required by {image.name}")
    return bundled.values()


def stage_runtime(executable, runtime_bins, system, objdump):
    """Make the build-tree executable runnable directly from Explorer."""
    libraries = runtime_dlls(executable, runtime_bins, system, objdump)
    filecmp.clear_cache()
    with tempfile.TemporaryDirectory(dir=executable.parent) as tmp:
        for library in libraries:
            target = executable.parent / library.name
            if target.is_file() and filecmp.cmp(target, library, shallow=False):
                continue
            staged = Path(tmp) / library.name
            shutil.copy2(library, staged)
            staged.replace(target)


def package_files(executable, data, runtime_bins, system, objdump):
    files = {EXECUTABLE: executable, "LICENSE": ROOT / "LICENSE"}
    js_license = executable.parent / "QuickJS-LICENSE.txt"
    if js_license.is_file():
        files["licenses/QuickJS-LICENSE.txt"] = js_license
    examples = ROOT / "sim/examples"
    files["Browser.cmd"] = examples / "Browser.cmd"
    files["WebView.cmd"] = examples / "WebView.cmd"
    for path in ("webview.bax", "resources/index.html", "resources/book.css",
                 "resources/book.js", "resources/trails/iset.html"):
        files[f"examples/webview/{path}"] = examples / "webview" / path
    for library in runtime_dlls(executable, runtime_bins, system, objdump):
        files[library.name] = library
        for pattern, package in RUNTIME_LICENSES.items():
            if fnmatchcase(library.name.casefold(), pattern):
                notices = library.parent.parent / "share" / "licenses" / package
                for notice in notices.rglob("*"):
                    if notice.is_file():
                        name = notice.relative_to(notices).as_posix()
                        files[f"licenses/runtime/{package}/{name}"] = notice
                break
    for source in data.rglob("*"):
        if source.is_file():
            path = Path("data") / source.relative_to(data)
            files[path.as_posix()] = source

    for source in (ROOT / "fonts/ubuntu").glob("Ubuntu-*.ttf"):
        files[f"fonts/{source.name}"] = source

    for source in (ROOT / "fonts/liberation").glob("Liberation*.ttf"):
        files[f"fonts/{source.name}"] = source

    for source in (ROOT / "fonts/dejavu").glob("DejaVuSans-*.ttf"):
        files[f"fonts/{source.name}"] = source

    for notice in ("fonts/dejavu/LICENSE.txt", "fonts/liberation/LICENSE.txt", "fonts/ubuntu/UFL.txt",
                   "fonts/material-symbols/Apache-2.0.txt",
                   "lib/lvgl/LICENCE.txt", "sim/third_party/tlsf/LICENSE"):
        files[f"licenses/{notice}"] = ROOT / notice
    return files


def write_zip(path, files):
    with zipfile.ZipFile(path, "w") as archive:
        for name, source in sorted(files.items()):
            entry = zipfile.ZipInfo(name)  # fixed timestamps independent of the checkout
            archive.writestr(entry, source.read_bytes(), compress_type=zipfile.ZIP_DEFLATED)


def check_run(command, cwd, env, expected=0):
    process = subprocess.run(
        command, cwd=cwd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        encoding="utf-8", errors="replace", timeout=60,
    )
    if process.returncode != expected:
        raise RuntimeError(
            f"Packaged simulator exited with {process.returncode}, expected {expected}\n{process.stdout}"
        )
    return process.stdout


def smoke_test(archive, script, system):
    with tempfile.TemporaryDirectory(prefix="telaos-zip-") as directory:
        root = Path(directory)
        bundle = root / "\u0422\u0435\u0441\u0442 \u7a7a\u95f4"
        work = root / "\u0420\u0430\u0431\u043e\u0442\u0430 \u7a7a\u95f4"
        work.mkdir()
        with zipfile.ZipFile(archive) as package:
            package.extractall(bundle)

        scenario = work / script.name
        shutil.copyfile(script, scenario)
        executable = bundle / EXECUTABLE
        shots = work / "shots"
        environment = os.environ.copy()
        environment["PATH"] = os.pathsep.join(map(str, (system, system.parent)))
        environment.pop("SDL_DYNAMIC_API", None)
        environment["SDL_VIDEODRIVER"] = "dummy"
        # Headless scripts and GUI smoke must leave the user's profile untouched.
        args = [str(executable), "--ephemeral"]
        output = check_run(
            [*args, "--headless", "--script", str(scenario), "--out", str(shots)], work, environment
        )
        if str(bundle / "data").replace("\\", "/") not in output.replace("\\", "/"):
            raise RuntimeError(f"Packaged simulator did not load data from the ZIP\n{output}")
        if not list(shots.glob("*.png")):
            raise RuntimeError(f"Packaged simulator produced no screenshots\n{output}")

        browser = bundle / "data/apps/web/web.bax"
        check_run([*args, "--headless", "--open", str(browser), "--run",
                   'wait 500; tap @one::help; wait 250; expect @one::heading "Как пользоваться"'],
                  work, environment)
        guide = bundle / "examples/webview/webview.bax"
        check_run([*args, "--headless", "--open", str(guide), "--run",
                   'wait 500; tap @reader::route; wait 250; expect @reader::heading "От станции к скалам"'],
                  work, environment)
        invalid = check_run(
            [*args, "--headless", "--data", str(work / "absent")], work, environment, expected=1
        )
        if "missing TelaOS resources" not in invalid:
            raise RuntimeError(f"Packaged simulator gave no missing resources diagnostic\n{invalid}")

        # A foreign DLL on PATH must not mask a missing dependency or replace
        # the SDL DLL shipped alongside the executable.
        foreign = root / "foreign-bin"
        foreign.mkdir()
        (foreign / "SDL2.dll").write_bytes(b"not a DLL")
        (foreign / "SDL3.dll").write_bytes(b"not a DLL")
        environment["PATH"] = str(foreign) + os.pathsep + environment["PATH"]
        output = check_run([*args, "--run", "wait 500; quit"], work, environment)
        if "SDL video 'dummy'" not in output:
            raise RuntimeError(f"Packaged simulator did not initialize SDL video\n{output}")
        print("ZIP smoke passed in a Unicode directory without developer runtime DLLs on PATH")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", required=True, type=Path)
    parser.add_argument("--data", default=ROOT / "data", type=Path)
    parser.add_argument("--runtime-bin", required=True, action="append", type=Path)
    parser.add_argument("--objdump")
    output = parser.add_mutually_exclusive_group(required=True)
    output.add_argument("--out", type=Path)
    output.add_argument("--stage-runtime", action="store_true", help="place DLLs next to the executable")
    parser.add_argument("--smoke", type=Path, help="extract and run the ZIP with a robot scenario")
    args = parser.parse_args(argv)
    if os.name != "nt":
        parser.error("this packager uses the Windows system DLL directory")
    objdump = args.objdump or shutil.which("objdump")
    if not objdump:
        parser.error("MinGW objdump must be on PATH")
    if not args.exe.is_file():
        parser.error(f"simulator executable not found: {args.exe}")
    if args.out and not ((args.data / "apps").is_dir() and (args.data / "system").is_dir()):
        parser.error(f"expected apps/ and system/ in {args.data}")
    if args.smoke and not args.smoke.is_file():
        parser.error(f"smoke scenario not found: {args.smoke}")

    try:
        system = system_directory()
        executable = args.exe.resolve()
        runtime_bins = [path.resolve() for path in args.runtime_bin]
        if args.stage_runtime:
            stage_runtime(executable, runtime_bins, system, objdump)
            return
        runtime_bins.append(executable.parent)
        files = package_files(executable, args.data, runtime_bins, system, objdump)
        out = args.out.resolve()
        out.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="telaos-pack-", dir=out.parent) as directory:
            archive = Path(directory) / out.name
            write_zip(archive, files)
            if args.smoke:
                smoke_test(archive, args.smoke, system)
            archive.replace(out)
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"{error}\n")
    print(f"Packaged {out} ({len(files)} files)")


if __name__ == "__main__":
    main()
