# SPDX-License-Identifier: GPL-3.0-or-later
"""Manual PASS evidence from real host report fixtures; never touches hardware."""
import argparse
import importlib.util
from pathlib import Path
import subprocess
import tempfile
import unittest
from zipfile import ZipFile
import zlib

ROOT = Path(__file__).resolve().parents[1]
PAIRS = ("word", "buffer", "no-save")


def load_analyzer():
    spec = importlib.util.spec_from_file_location("sd_check", ROOT / "tools/B2S_SD_Check.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def capture(folder):
    # The production session host test already exports the manual receipts.
    for name in ("suite_write", "suite_nosave", "bypass"):
        (folder / name).mkdir(parents=True)
    binary = folder / "session"
    sources = ["arm9/source/" + name + ".cpp" for name in
               ("diagnostics", "flasher", "save_test", "eeprom", "readback", "report")]
    wraps = "open close read write fsync fopen fclose stat opendir closedir readdir chdir".split()
    subprocess.run(["g++", "-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-function", "-Itests", "-Itests/host_shim", "-Iarm9/include",
                    *sources, "tests/test_session.cpp",
                    "-Wl," + ",".join("--wrap=" + name for name in wraps), "-o", str(binary)],
                   cwd=ROOT, check=True)
    import os
    subprocess.run([str(binary)], cwd=ROOT, env=dict(os.environ, SAMPLES=str(folder)), check=True)


def reseal(raw, changes):
    body, footer = raw.rsplit(b"BODY_CRC32=", 1)
    if not footer.endswith(b"\nREPORT_END\n"):
        raise ValueError("not a complete host receipt")
    keys = {key.encode(): value for key, value in changes.items()}
    lines = []
    for line in body.splitlines(keepends=True):
        key, sep, _ = line.partition(b"=")
        if sep and key in keys:
            value = keys.pop(key)
            if value is not None:
                lines.append(key + b"=" + value.encode() + b"\n")
        else:
            lines.append(line)
    for key, value in keys.items():
        if value is None:
            raise ValueError("missing fixture field: " + key.decode())
        lines.append(key + b"=" + value.encode() + b"\n")
    body = b"".join(lines)
    return body + f"BODY_CRC32={zlib.crc32(body):08X}\nREPORT_END\n".encode()


class ManualEvidence(unittest.TestCase):
    def check_pair(self, raw, outcome, consistent):
        # Derive the filename namespace from the real report, not the branch version.
        self.analyzer.parse(raw)
        version = raw.split(b" v", 1)[1].split(b" ", 1)[0].decode().split(".")
        namespace = f"{int(version[1])}{int(version[2]):02d}"
        names = [kind + namespace + "0096.TXT" for kind in "BR"]
        with tempfile.TemporaryDirectory() as tmp:
            archive = Path(tmp) / "manual.zip"
            with ZipFile(archive, "w") as z:
                for name in names:
                    z.writestr(name, raw)
            result = self.analyzer.audit(archive)
        for name in names:
            details = result["reports"][name]
            self.assertEqual(details["txt_integrity"], "PASS")
            self.assertEqual(details["manual_result"], outcome)
            self.assertEqual(details["manual_consistent"], consistent, result)
            self.assertEqual(name not in result["errors"], outcome == "PASS" and consistent)
            if not consistent:
                self.assertIn("противоречивый результат ручной записи", result["errors"][name])
                self.assertIn("допуск NOR", result["errors"][name])

    def test_original_outcomes(self):
        outcomes = ("PASS", "FAIL", "FAIL", "FAIL", "CANCELLED", "FAIL", "FAIL", "CANCELLED") * 2
        for i, outcome in enumerate(outcomes + ("PASS",)):
            file = f"manual_pre_{i}.dat" if i < 16 else "manual_no_save.dat"
            with self.subTest(file=file):
                self.check_pair((self.folder / file).read_bytes(), outcome, True)

    def test_contradictions(self):
        cases = [
            {"restored": "0"}, {"command_probe": "0"}, {"CFI_valid": "0"},
            {"ID_match": "0"}, {"capacity_uncertain": "1"}, {"ROM_RTC_hint": "1"},
            {"profile_matches": "2"}, {"NOR_driver": "none"}, {"CFI_command_set": "0001"},
            {"CFI_command_set": "0000"}, {"CFI_stride": "0"}, {"CFI_stride": "2"}, {"CFI_encoding": "1"}, {"CFI_region_0": "127 x 131072"},
            {"CFI_region_0": "128 x 131071"}, {"CFI_region_0": None},
            {"CFI_region_1": "1 x 131072"}, {"CFI_bytes": "0"}, {"ROM_limit": "1"},
            {"profile_min": "0"}, {"ROM_test_bytes": "0"}, {"ROM_test_attempted": "0"},
            {"ROM_test_bad_bytes": "1"}, {"ROM_test_bad_bits": "1"},
            {"ROM_file_bytes": "16777217"}, {"compatibility": "Not established"},
            {"ROM_limit": "4294967296"}, {"CFI_bytes": "9" * 5000},
            {"ROM_file_bytes": "-1"}, {"capacity_uncertain": None},
            {"CFI_bytes": "67108864", "CFI_region_0": "512 x 131072"},
            {"ROM_limit": "33554432", "ROM_test_bytes": "33554432"},
            {"profile_min": "8388608"}, {"ROM_file_bytes": "0"},
            {"CFI_region_0": "32768 x 512"},
            {"CFI_region_0": "16 x 1048576"},
        ]
        for label, raw in self.healthy():
            for changes in cases:
                with self.subTest(kind=label, fields=list(changes), variant=len(str(changes))):
                    self.check_pair(reseal(raw, changes), "PASS", False)

    def healthy(self):
        return zip(PAIRS, ((self.folder / file).read_bytes() for file in
                           ("manual_pre_0.dat", "manual_pre_8.dat", "manual_no_save.dat")))

    def test_driver_and_32mib_boundary(self):
        wide = {"CFI_bytes": "33554432", "CFI_region_0": "256 x 131072"}
        healthy = dict(self.healthy())
        # Reduced ROM_limit does not change the physical EEPROM overlap.
        with self.subTest(kind="no-save", fields=wide):
            self.check_pair(reseal(healthy["no-save"], wide), "PASS", False)
        for label in ("word", "buffer"):
            raw = reseal(healthy[label], wide)
            self.check_pair(raw, "PASS", True)
            for changes in ({"SAVE_tested": "0"}, {"SAVE_test_attempted": "0"},
                            {"SAVE_test_passed": "0"}, {"SAVE_test_bytes": "0"},
                            {"SAVE_test_bad_bytes": "1"}, {"SAVE_test_bad_bits": "1"},
                            {"SAVE_type": "EEPROM 512 B"}, {"SAVE_raw_id": "0001"},
                            {"SAVE_bytes": "32767", "SAVE_test_bytes": "32767"}):
                with self.subTest(kind=label, fields=changes):
                    self.check_pair(reseal(raw, changes), "PASS", False)
        # Synthesized positive controls exercise both allowed encodings and None
        # on a board with independently reported parallel SAVE evidence.
        self.check_pair(reseal(healthy["word"], {"NOR_driver": "AMD swap D0/D1",
                                                "CFI_encoding": "1"}), "PASS", True)
        none = dict(wide, SAVE_type="SRAM/FRAM", SAVE_bytes="32768", SAVE_tested="1",
                    SAVE_test_attempted="1", SAVE_test_passed="1", SAVE_test_bytes="32768")
        self.check_pair(reseal(healthy["no-save"], none), "PASS", True)
        for kind, size, raw_id in (("FLASH 64 KiB", "65536", "BFD4"),
                                   ("FLASH 128 KiB", "131072", "C209")):
            valid = dict(none, SAVE_type=kind, SAVE_bytes=size, SAVE_raw_id=raw_id,
                         SAVE_test_bytes=size)
            with self.subTest(kind=kind):
                self.check_pair(reseal(healthy["no-save"], valid), "PASS", True)
                self.check_pair(reseal(healthy["no-save"], dict(valid, SAVE_raw_id="0000")),
                                "PASS", False)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--fixtures", type=Path)
    args = parser.parse_args()
    ManualEvidence.analyzer = load_analyzer()
    with tempfile.TemporaryDirectory() as tmp:
        ManualEvidence.folder = args.fixtures.resolve() if args.fixtures else Path(tmp)
        if not args.fixtures:
            capture(ManualEvidence.folder)
        unittest.main(argv=[__file__], verbosity=2)
