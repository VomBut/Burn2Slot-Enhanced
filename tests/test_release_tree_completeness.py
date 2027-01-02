#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""INT-02 tree completeness: real runner, synthetic HOST/ARM commands only."""
import contextlib
import io
import os
from pathlib import Path
import shutil
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

from release_check import PHYSICAL, STAGES, execute, unpack
from test_release_check import TARGET, VERSION, SyntheticRun, archive, make_source


def put(root, relative, data=b"fixture"):
    path = root / relative
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def build_outputs(root):
    # Layout from the two Makefiles: object/dependency files and linker maps
    # in build directories, ELF and ROM in the target's parent.
    for path in ("build/normal.o", "build/normal.d", "build/" + TARGET + ".map",
                 "gba_test/build/main.o", "gba_test/build/main.d",
                 "gba_test/build/B2SE_SaveTest.map", "gba_test/B2SE_SaveTest.elf"):
        put(root, path)


class TreeCompleteness(unittest.TestCase):
    def run_case(self, *, phase=None, copy="a", mutation=None, bad_path=None):
        with TemporaryDirectory() as directory:
            root = Path(directory)
            src = make_source()
            src.update({"arm9/source/normal.cpp": b"// synthetic\n",
                        "arm9/include/normal.h": b"// synthetic\n",
                        "gba_test/source/main.c": b"/* synthetic */\n"})
            z = root / "source.zip"
            expected = archive(z, src)
            dummy = root / "sdk"
            dummy.write_bytes(b"synthetic SDK")
            out = root / "out"

            class TreeRun(SyntheticRun):
                def cmd_step(self, name, command, cwd):
                    result = super().cmd_step(name, command, cwd)
                    if name.startswith("gba_build_"):
                        build_outputs(cwd)
                    if name == "host_save" and phase == "source_after_host":
                        mutation(self.out / ("work_" + copy))
                    if name == "artifact_negative" and phase == "source_after_build":
                        mutation(self.out / ("work_" + copy))
                    return result

            def unpack_with_mutation(files, folder):
                unpack(files, folder)
                if phase == "source" and folder.name == "work_" + copy:
                    mutation(folder)

            with contextlib.redirect_stdout(io.StringIO()), \
                    patch("release_check.sdk_paths", return_value=(root, root, [dummy], dummy)), \
                    patch("release_check.unpack", side_effect=unpack_with_mutation):
                run = TreeRun(out, VERSION, expected)
                execute(run, z, VERSION, expected, None, None)
            manifest = run.manifest
            self.assertTrue(all(v["status"] == "BLOCKED" for v in manifest["physical"].values()))
            self.assertEqual(set(manifest["physical"]), set(PHYSICAL))
            if phase is None:
                self.assertEqual(manifest["overall"], "HOST_ARM_PASS_DS_BLOCKED")
                self.assertEqual(set(manifest["artifacts"]), {TARGET + ".nds", "B2SE_SaveTest.gba"})
            else:
                self.assertEqual(manifest["stages"][phase]["status"], "FAIL", manifest["overall"])
                self.assertIn("work_" + copy + "/" + bad_path, manifest["stages"][phase]["error"])
                self.assertEqual(manifest["overall"], "FAIL")
                self.assertTrue(all(manifest["stages"][s]["status"] == "NOT_RUN"
                                    for s in STAGES[STAGES.index(phase) + 1:]))
                self.assertFalse(manifest["artifacts"])
                self.assertFalse((out / "artifacts").exists())
                # Invalid tree is reported, never cleaned up by the checker.
                if bad_path not in ("arm9/source/normal.cpp",):
                    self.assertTrue(os.path.lexists(out / ("work_" + copy) / bad_path))

    def test_clean_source_and_normal_build(self):
        self.run_case()

    def test_unexpected_entries_in_both_copies(self):
        for phase, paths in (
            ("source", ["arm9/source/new.cpp", "build/normal.o"]),
            ("source_after_host", ["arm9/source/new.cpp", "arm9/include/new.h",
                                   "gba_test/source/new.c", "build/normal.o"]),
            ("source_after_build", ["arm9/source/new.cpp", "gba_test/source/new.c",
                                    "build/new.h", "build/unlisted.o",
                                    "gba_test/build/main.c", "build/nested/normal.o",
                                    "wrong-version.nds", "arm9/source/normal.o"]),
        ):
            for copy in ("a", "b"):
                for path in paths:
                    # For a novel directory, the diagnostic may identify the directory itself.
                    named = "build" if phase != "source_after_build" and path.startswith("build/") else path
                    if path == "build/nested/normal.o":
                        named = "build/nested"
                    with self.subTest(phase=phase, copy=copy, path=path):
                        self.run_case(phase=phase, copy=copy,
                                      mutation=lambda root: put(root, path), bad_path=named)

    def test_links_empty_directories_and_special_files(self):
        def ancestor_link(root):
            source = root / "arm9/source"
            outside = root.parent / "copied-source"
            shutil.copytree(source, outside)
            shutil.rmtree(source)
            source.symlink_to(outside, target_is_directory=True)

        def output_link(root):
            path = root / "build/normal.o"
            data = path.read_bytes()
            other = root.parent / "copied-object"
            other.write_bytes(data)
            path.unlink()
            path.symlink_to(other)

        def hard_link(root):
            path = root / "arm9/source/normal.cpp"
            other = root.parent / "hard-linked-source"
            os.link(path, other)

        for phase, path, action in (
            ("source_after_host", "arm9/source", ancestor_link),
            ("source_after_host", "arm9/source/normal.cpp", hard_link),
            ("source_after_host", "arm9/empty", lambda root: (root / "arm9/empty").mkdir()),
            ("source_after_host", "arm9/link", lambda root: (root / "arm9/link").symlink_to("missing")),
            ("source_after_build", "build/normal.o", output_link),
            ("source_after_build", "build/fifo.o", lambda root: os.mkfifo(root / "build/fifo.o")),
        ):
            for copy in ("a", "b"):
                with self.subTest(phase=phase, copy=copy, path=path):
                    self.run_case(phase=phase, copy=copy, mutation=action, bad_path=path)

    def test_missing_or_changed_source(self):
        path = "arm9/source/normal.cpp"
        for phase in ("source_after_host", "source_after_build"):
            for copy in ("a", "b"):
                for action in (lambda root: (root / path).unlink(),
                               lambda root: put(root, path, b"changed")):
                    with self.subTest(phase=phase, copy=copy, action=action):
                        self.run_case(phase=phase, copy=copy, mutation=action, bad_path=path)


if __name__ == "__main__":
    unittest.main()
