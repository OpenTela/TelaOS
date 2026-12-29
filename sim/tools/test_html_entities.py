"""Compare the actual C++ decoder with every spelling in Python's HTML5 dataset."""
from html.entities import html5
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
CXX = shutil.which("g++") or shutil.which("clang++")
DRIVER = r"""
#include "utils/string_utils.h"
#include <cstdio>
#include <iostream>
int main() {
    using namespace UI::StringUtils;
    std::string input;
    while (std::getline(std::cin, input)) {
        auto value = decodeEntities(P::String(input.c_str()), EntityContext::Text);
        for (unsigned char c : value) std::printf("%02x", static_cast<unsigned>(c));
        std::puts("");
    }
}
"""


class HtmlEntities(unittest.TestCase):
    def test_table(self):
        subprocess.run([sys.executable, ROOT / "scripts/make_html_entities.py", "--check"], check=True)

    @unittest.skipUnless(CXX, "needs a C++ compiler")
    def test_all_names(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)
            (path / "driver.cpp").write_text(DRIVER, encoding="utf-8")
            exe = path / ("entities.exe" if os.name == "nt" else "entities")
            subprocess.run([CXX, "-std=c++17", "-I", ROOT / "src", "-I", ROOT / "ci/stubs",
                            path / "driver.cpp", ROOT / "src/utils/string_utils.cpp", "-o", exe], check=True)
            data = "".join(f"&{name}\n" for name in html5)
            rows = subprocess.check_output([exe], input=data, text=True, timeout=15).splitlines()
            self.assertEqual(len(rows), len(html5))
            for name, result in zip(html5, rows):
                self.assertEqual(bytes.fromhex(result), html5[name].encode("utf-8"), name)


if __name__ == "__main__":
    unittest.main()
