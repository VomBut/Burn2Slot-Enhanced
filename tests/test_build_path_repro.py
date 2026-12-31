# SPDX-License-Identifier: GPL-3.0-or-later
"""M09-01a: host g++ and GNU objcopy only. No SDK, NDS or release claim."""

from pathlib import Path
import subprocess
import tempfile
import unittest


class BuildPathRepro(unittest.TestCase):
    def test_sdk_path_in_allocated_data(self):
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp).resolve()
            source = work / "main.cpp"
            source.write_text('#include <nds/arm9/background.h>\n', encoding="ascii")
            roots = (work / "sdk", work / "different length" / "devkitpro")
            header = Path("libnds/include/nds/arm9/background.h")
            for root in roots:
                target = root / header
                target.parent.mkdir(parents=True)
                # Model a live __FILE__ string, independent of debug sections.
                target.write_text(
                    '__attribute__((used, section(".b2s_path")))\n'
                    'static const char record[] = __FILE__ "\\0" MARK;\n',
                    encoding="ascii",
                )

            def build(root, mapping=None, mark="A"):
                flags = [f"-{mapping}-prefix-map={root}=/opt/devkitpro"] if mapping else []
                subprocess.run(
                    ["g++", "-std=gnu++17", "-O2", "-g", "-I", str(root / "libnds/include"),
                     f'-DMARK="{mark}"', *flags, "-c", "main.cpp", "-o", "main.o"],
                    cwd=work, check=True,
                )
                subprocess.run(
                    ["objcopy", "-O", "binary", "--only-section=.b2s_path",
                     "main.o", "record.bin"], cwd=work, check=True,
                )
                return (work / "record.bin").read_bytes()

            plain = [build(root) for root in roots]
            self.assertNotEqual(*plain)
            for root, data in zip(roots, plain):
                self.assertEqual(data, bytes(root / header) + b"\0A\0")
                self.assertEqual(build(root, "fdebug"), data)

            mapped = [build(root, "ffile") for root in roots]
            self.assertEqual(*mapped)
            self.assertEqual(mapped[0], bytes(Path("/opt/devkitpro") / header) + b"\0A\0")
            # A real content difference must survive normalization.
            self.assertNotEqual(build(roots[1], "ffile", "B"), mapped[0])


if __name__ == "__main__":
    unittest.main()
