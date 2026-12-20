"""Verify that the board profile sees the VM, then gets its memory back."""
import json
from pathlib import Path
import sys


def check(folder):
    def memory(name):
        return json.loads((folder / f"{name}.json").read_text(encoding="utf-8"))["mem"]

    before, lua, after = map(memory, ("html1", "lua", "html2"))
    for snapshot in (before, lua, after):
        for region in ("dram", "psram"):
            if snapshot[region]["failed"]:
                raise ValueError(f"{region} allocation failures: {snapshot}")
    # Compare the same two tiny apps after both have been drawn. The VM's
    # working set is much larger than the difference in their widgets. A VM
    # running on the host allocator, or surviving the switch, fails here.
    released = lua["psram"]["free"] - before["psram"]["free"]
    if released < 64 * 1024:
        raise ValueError(f"Only {released} bytes of PSRAM released when leaving JS")
    for region in ("dram", "psram"):
        lost = before[region]["free"] - after[region]["free"]
        if lost > 4096:
            raise ValueError(f"{region} lost {lost} bytes on reopening the same page")
    print(f"JS to Lua: {released} bytes of PSRAM released, peak stack {after['stack']['used']} bytes")


if __name__ == "__main__":
    check(Path(sys.argv[1]))
