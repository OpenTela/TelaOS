"""Pinned QuickJS-NG source tree shared by the simulator and firmware builds."""
import hashlib
import os
from pathlib import Path
import shutil
import sys
import tarfile
import tempfile
import urllib.request

VERSION = "0.18.0"
SHA256 = "28bcd89aa3683fd2a946537e5ce3f11cc46b5cbf3383c7561aaef3df5ff9f1dd"
URL = f"https://codeload.github.com/quickjs-ng/quickjs/tar.gz/refs/tags/v{VERSION}"
SOURCES = ("dtoa.c", "libregexp.c", "libunicode.c", "quickjs.c")


def sources(directory=None):
    """Use a supplied checkout as-is, otherwise publish one verified cache atomically."""
    override = directory or os.environ.get("TELA_QUICKJS_DIR")
    if override:
        root = Path(override).resolve()
    else:
        cache = Path(__file__).resolve().parents[1] / "build" / "html-js"
        root = cache / f"quickjs-{VERSION}"
        if not root.is_dir():
            cache.mkdir(parents=True, exist_ok=True)
            with tempfile.TemporaryDirectory(dir=cache) as tmp:
                archive = Path(tmp) / "quickjs.tar.gz"
                with urllib.request.urlopen(URL, timeout=60) as response, archive.open("wb") as out:
                    shutil.copyfileobj(response, out)
                if hashlib.sha256(archive.read_bytes()).hexdigest() != SHA256:
                    raise ValueError("QuickJS archive SHA-256 mismatch")
                tree = Path(tmp) / "src"
                tree.mkdir()
                with tarfile.open(archive, "r:gz") as package:
                    for member in package:
                        folder, _, name = member.name.partition("/")
                        if folder != root.name or not member.isfile() or Path(name).name != name:
                            continue
                        if name in SOURCES or name == "LICENSE" or name.endswith(".h"):
                            with package.extractfile(member) as src, (tree / name).open("wb") as dst:
                                shutil.copyfileobj(src, dst)
                try:
                    tree.rename(root)
                except OSError:
                    if not root.is_dir():
                        raise
    for name in (*SOURCES, "quickjs.h", "LICENSE"):
        if not (root / name).is_file():
            raise FileNotFoundError(root / name)
    return root


if __name__ == "__main__":
    print(sources(*sys.argv[1:]).as_posix())
    print(";".join(SOURCES))
