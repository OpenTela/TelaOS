"""Opt in per PlatformIO build without cloning a board environment."""
import os
import sys

Import("env")

setting = os.environ.get("TELA_SUPPORT_JS", env.GetProjectOption("custom_tela_support_js", "0"))
if setting.lower() not in ("0", "1", "on", "off"):
    raise ValueError("TELA_SUPPORT_JS must be 0, 1, ON or OFF")
if setting.lower() in ("1", "on"):
    sys.path.insert(0, env.subst("$PROJECT_DIR/scripts"))
    import quickjs
    sys.path.pop(0)
    root = quickjs.sources()
    env.Append(CPPDEFINES=[("TELA_SUPPORT_JS", 1)], CPPPATH=[str(root)])
    for name in quickjs.SOURCES:
        # Xtensa has no 64-bit atomic operations. Keep these flags private to the VM.
        obj = env.Object("$BUILD_DIR/quickjs/" + name + ".o", str(root / name),
                         CFLAGS=["$CFLAGS", "-DNDEBUG", "-D__STDC_NO_ATOMICS__=1"])
        env.Append(PIOBUILDFILES=obj)
