# SPDX-License-Identifier: GPL-3.0-or-later
"""#176 standalone HOST contract for an independently supplied Git manifest.

Compare file membership and Git SHA-1 blob IDs without extracting. The
manifest must already belong to the intended Git commit and package scope.
No provenance, ZIP SHA-256, file-mode equivalence or real release claim.
"""
import hashlib
import io
import re
import stat
import unittest
import warnings
import zipfile

ROOT = "Burn2Slot_Enhanced"
MAX_MEMBER = 16 * 1024**2
MAX_CONTENT = 64 * 1024**2
MAX_MEMBERS = 4000
MAX_ZIP = 32 * 1024**2


class Mismatch(ValueError):
    pass


def require(ok, message):
    if not ok:
        raise Mismatch(message)


def blob_id(data):
    return hashlib.sha1(b"blob " + str(len(data)).encode("ascii") + b"\0" + data).hexdigest()


def parts(name):
    require(name.isascii() and all(32 <= ord(c) < 127 for c in name)
            and "\\" not in name and ":" not in name, "ambiguous path: " + repr(name))
    split = name.split("/")
    require(all(p and p not in (".", "..") and not p.endswith((" ", "."))
                for p in split), "ambiguous path: " + repr(name))
    return split


def canonical_prefixes(name, table):
    path = parts(name)
    for i in range(1, len(path) + 1):
        prefix = "/".join(path[:i])
        require(table.setdefault(prefix.lower(), prefix) == prefix,
                "case-conflicting path: " + prefix)


def compare(raw, manifest):
    # Manifest is a sequence, so duplicate entries cannot disappear via dict().
    expected, prefixes = {}, {}
    require(len(raw) <= MAX_ZIP, "ZIP size")
    for name, oid in manifest:
        canonical_prefixes(name, prefixes)
        require(name not in expected, "duplicate manifest: " + name)
        require(re.fullmatch("[0-9a-f]{40}", oid) is not None, "invalid blob ID")
        expected[name] = oid
    require(0 < len(expected) <= MAX_MEMBERS, "manifest count")
    parents = {"/".join(parts(name)[:i])
               for name in expected for i in range(1, len(parts(name)))}
    require(not (expected.keys() & parents), "manifest file/directory conflict")
    seen, files, spelling = set(), set(), {}
    total = 0
    with zipfile.ZipFile(io.BytesIO(raw)) as z:
        require(0 < len(z.infolist()) <= MAX_MEMBERS, "member count")
        for info in z.infolist():
            name = info.filename
            require(name == info.orig_filename, "ambiguous original name")
            directory = info.is_dir()
            name = name[:-1] if directory else name
            canonical_prefixes(name, spelling)
            require(name not in seen, "duplicate ZIP member: " + name)
            seen.add(name)
            components = parts(name)
            require(components[0] == ROOT, "wrong root: " + name)
            rel = "/".join(components[1:])
            mode = stat.S_IFMT(info.external_attr >> 16)
            require(mode in (0, stat.S_IFDIR if directory else stat.S_IFREG),
                    "nonregular member: " + name)
            if directory:
                require(not rel or rel in parents, "extra directory: " + rel)
                require(info.file_size == 0, "directory content: " + rel)
                continue
            require(rel in expected, "extra file: " + rel)
            total += info.file_size
            require(0 <= info.file_size <= MAX_MEMBER and total <= MAX_CONTENT,
                    "expanded size limit")
            with z.open(info, "r") as member:
                data = member.read(MAX_MEMBER + 1)
            require(len(data) == info.file_size, "length mismatch: " + rel)
            require(blob_id(data) == expected[rel], "blob mismatch: " + rel)
            files.add(rel)
    require(files == expected.keys(), "missing files: " + ", ".join(sorted(expected.keys()-files)))
    return len(files)


def archive(entries):
    buf = io.BytesIO()
    with warnings.catch_warnings():
        warnings.filterwarnings("ignore", message="Duplicate name:")
        with zipfile.ZipFile(buf, "w", zipfile.ZIP_DEFLATED) as z:
            for name, data in entries:
                z.writestr(name, data)
    return buf.getvalue()


class Identity(unittest.TestCase):
    def setUp(self):
        self.data = {"Makefile": b"all:\n", "arm9/source/a.cpp": b"// synthetic\n",
                     "doc/empty": b"", "doc/raw.bin": b"\x00\xff\r\n"}
        self.manifest = [(p, blob_id(b)) for p, b in self.data.items()]
        self.entries = [(ROOT + "/" + p, b) for p, b in self.data.items()]

    def rejects(self, entries, message, manifest=None):
        with self.assertRaisesRegex(Mismatch, message):
            compare(archive(entries), self.manifest if manifest is None else manifest)

    def test_match(self):
        # Known Git blob ID for the empty file, independent of computed manifest.
        self.assertEqual(blob_id(b""), "e69de29bb2d1d6434b8b29ae775ad8c2e48c5391")
        self.assertEqual(blob_id(b"all:\n"), "1263948fb882b8c4fd639b01e17969c825e79619")
        self.assertEqual(compare(archive(self.entries), self.manifest), 4)
        dirs = [(ROOT + "/", b""), (ROOT + "/arm9/", b""),
                (ROOT + "/arm9/source/", b""), (ROOT + "/doc/", b"")]
        self.assertEqual(compare(archive(dirs + self.entries[::-1]), self.manifest), 4)

    def test_content_and_membership(self):
        changed = self.entries.copy()
        changed[0] = (changed[0][0], b"all;\n")
        self.rejects(changed, "blob mismatch")
        self.rejects(self.entries[:-1], "missing files")
        self.rejects(self.entries + [(ROOT + "/extra", b"x")], "extra file")
        self.rejects(self.entries + [self.entries[0]], "duplicate ZIP")
        self.rejects(self.entries + [(ROOT + "/Makefile/", b"")], "duplicate ZIP")
        self.rejects(self.entries + [(ROOT + "/emptydir/", b"")], "extra directory")

    def test_paths(self):
        for wrong, reason in (("wrong/Makefile", "wrong root"),
                              ("/"+ROOT+"/Makefile", "ambiguous path"),
                              (ROOT+"/../Makefile", "ambiguous path"),
                              (ROOT+"/./Makefile", "ambiguous path"),
                              (ROOT+"//Makefile", "ambiguous path"),
                              (ROOT+"\\Makefile", "ambiguous path"),
                              (ROOT+"/Makefile.", "ambiguous path"),
                              (ROOT+"/Makefile ", "ambiguous path"),
                              (ROOT+"/makefile", "case-conflicting"),
                              (ROOT+"/ARM9/source/b.cpp", "case-conflicting")):
            with self.subTest(wrong=wrong):
                self.rejects(self.entries + [(wrong, b"x")], reason)

    def test_manifest_and_nonregular(self):
        self.rejects(self.entries, "duplicate manifest", self.manifest+self.manifest[:1])
        self.rejects(self.entries, "case-conflicting", self.manifest+[("DOC/x", blob_id(b""))])
        self.rejects(self.entries, "invalid blob ID", [("Makefile", "bad")])
        self.rejects(self.entries, "file/directory conflict",
                     self.manifest+[("doc", blob_id(b""))])
        link = zipfile.ZipInfo(self.entries[0][0])
        link.create_system = 3
        link.external_attr = (stat.S_IFLNK | 0o777) << 16
        self.rejects([(link, b"elsewhere")] + self.entries[1:], "nonregular member")


if __name__ == "__main__":
    unittest.main()
