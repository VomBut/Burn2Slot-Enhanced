#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Сбор отчётов B2S 0.3.53 на ПК: только чтение, Python 3.9+."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import sys
import zipfile

NAME = re.compile(r"[BRST]353[0-9]{4}\.(TXT|TMP)", re.ASCII | re.IGNORECASE)
MAX_BYTES = 32 * 1024 * 1024
MAX_FILES = 4000
RECEIPTS_LIMIT = 65536


def snapshot(path, limit):
    """Single bounded read, refusing nonregular files/links and unstable snapshots."""
    before = path.lstat()
    if not stat.S_ISREG(before.st_mode) or before.st_size > limit:
        raise ValueError("не обычный файл или превышен лимит размера")
    flags = os.O_RDONLY | getattr(os, "O_BINARY", 0) | getattr(os, "O_NOFOLLOW", 0) | getattr(os, "O_NONBLOCK", 0)
    with os.fdopen(os.open(path, flags), "rb") as f:
        opened = os.fstat(f.fileno())
        def identity(s):
            return (s.st_dev, s.st_ino, s.st_size, s.st_mtime_ns, s.st_ctime_ns)
        if not stat.S_ISREG(opened.st_mode) or identity(opened) != identity(before):
            raise ValueError("файл изменился перед чтением")
        data = f.read(before.st_size + 1)
        after = os.fstat(f.fileno())
    if len(data) != before.st_size or identity(after) != identity(before) or identity(path.lstat()) != identity(before):
        raise ValueError("файл изменился при чтении")
    return data


def capture(folder, output, receipts=None):
    folder, output = Path(folder), Path(output)
    if folder.is_symlink() or not folder.is_dir():
        raise ValueError("выберите обычную папку отчётов")
    folder = folder.resolve()
    if output.is_symlink():
        raise ValueError("выходной ZIP не должен быть ссылкой")
    output = output.resolve()
    if output.suffix.lower() != ".zip" or output == folder or folder in output.parents:
        raise ValueError("выберите новый ZIP вне исходной папки, на ПК")
    if output.exists():
        raise FileExistsError("выходной файл уже существует")
    note = snapshot(Path(receipts), RECEIPTS_LIMIT) if receipts is not None else None
    names = sorted((p for p in folder.iterdir() if NAME.fullmatch(p.name)),
                   key=lambda p: (p.name.upper(), p.name))
    manifest = {"format": "B2S-DS-INTAKE-1", "firmware": "0.3.53",
                "hardware_verdict": "UNTESTED_BY_COLLECTOR", "files": [],
                "issues": [], "receipts_included": note is not None}
    issues = manifest["issues"]
    if not names:
        issues.append("нет файлов отчётов этой версии")
    if len(names) > MAX_FILES:
        issues.append("превышен лимит 4000 файлов; сохранены первые 4000 имён")
    total = 0
    seen = set()
    # Exclusive creation. Never delete, rename or repair files in source folder.
    # Any fatal output error propagates; a partial output must not be used as evidence.
    with zipfile.ZipFile(output, "x", compression=zipfile.ZIP_DEFLATED) as z:
        for path in names[:MAX_FILES]:
            key = path.name.upper()
            if key in seen:
                issues.append("имена различаются только регистром: " + path.name)
            seen.add(key)
            try:
                data = snapshot(path, MAX_BYTES - total)
            except (OSError, ValueError):
                issues.append("не удалось безопасно прочитать: " + path.name)
                manifest["files"].append({"name": path.name, "status": "not_captured"})
                continue
            z.writestr(path.name, data)
            total += len(data)
            manifest["files"].append({"name": path.name, "status": "captured",
                                      "bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()})
        if note is not None:
            z.writestr("receipts.txt", note)
        manifest["capture_status"] = "PARTIAL" if issues else "CAPTURED"
        z.writestr("intake_manifest.json", json.dumps(manifest, ensure_ascii=False, indent=2).encode("utf-8"))
    # Verify finished archive; report success only after reopening.
    with zipfile.ZipFile(output) as z:
        if z.testzip() is not None:
            raise ValueError("ошибка контрольного чтения ZIP")
        for item in manifest["files"]:
            if item["status"] == "captured":
                if hashlib.sha256(z.read(item["name"])).hexdigest() != item["sha256"]:
                    raise ValueError("не совпал SHA256 внутри ZIP")
        if note is not None and z.read("receipts.txt") != note:
            raise ValueError("не совпали квитанции")
        if json.loads(z.read("intake_manifest.json")) != manifest:
            raise ValueError("не совпала опись ZIP")
    return manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", help="папка с отчётами S353/B353/R353/T353")
    parser.add_argument("output", help="новый ZIP на ПК, вне исходной папки")
    parser.add_argument("--receipts", help="необязательный текст с экранными квитанциями")
    args = parser.parse_args()
    try:
        result = capture(args.source, args.output, args.receipts)
    except (OSError, ValueError, RuntimeError, zipfile.BadZipFile) as exc:
        print("Сбор не завершён; не используйте недописанный ZIP: " + str(exc), file=sys.stderr)
        return 2
    print(result["capture_status"] + ": скопировано " + str(sum(x["status"] == "captured" for x in result["files"])) + " файлов")
    for issue in result["issues"]:
        print(issue)
    print("Это сбор данных, не проверка DS. Передайте ZIP и фотографии экранов.")
    return 1 if result["issues"] else 0


if __name__ == "__main__":
    sys.exit(main())
