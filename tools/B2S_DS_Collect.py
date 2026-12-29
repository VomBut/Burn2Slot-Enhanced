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


def identity(info):
    return (info.st_dev, info.st_ino, info.st_mode, info.st_size,
            info.st_mtime_ns, info.st_ctime_ns)


def directory_identity(folder):
    info = folder.lstat()
    if not stat.S_ISDIR(info.st_mode):
        raise ValueError("папка отчётов перестала быть обычной папкой")
    # Membership is checked separately; unrelated file changes need not
    # invalidate a stable set of reports.
    return (info.st_dev, info.st_ino, info.st_mode)


def report_names(folder):
    return sorted((p for p in folder.iterdir() if NAME.fullmatch(p.name)),
                  key=lambda p: (p.name.upper(), p.name))


def verify_capture_boundary(folder, folder_id, names, initial, manifest):
    """Best-effort before/after checks, not an atomic directory snapshot."""
    issues = manifest["issues"]
    try:
        if directory_identity(folder) != folder_id:
            raise ValueError("папка заменена")
        final_names = {p.name for p in report_names(folder)}
    except (OSError, ValueError):
        issues.append("не удалось повторно проверить состав папки отчётов")
        return

    original_names = {p.name for p in names}
    added = sorted(final_names - original_names, key=lambda k: (k.upper(), k))
    removed = original_names - final_names
    if added:
        issues.append("во время сбора появились новые имена отчётов: " + str(len(added)))
        room = MAX_FILES - len(manifest["files"])
        for name in added[:room]:
            manifest["files"].append({"name": name, "status": "not_captured"})
        if len(added) > room:
            issues.append("новые имена не поместились в лимит описи: " + str(len(added) - room))
    if removed:
        issues.append("во время сбора исчезли имена отчётов: " + str(len(removed)))
    for name, before in initial.items():
        if name in removed:
            issues.append("имя отчёта исчезло: " + name)
            continue
        try:
            after = identity((folder / name).lstat())
        except OSError:
            issues.append("не удалось повторно проверить сведения о файле: " + name)
            continue
        if after != before:
            issues.append("файл изменился во время сбора: " + name)
    try:
        if directory_identity(folder) != folder_id:
            raise ValueError("папка заменена")
    except (OSError, ValueError):
        issues.append("папка изменилась при повторной проверке")


def snapshot(path, limit):
    """Single bounded read, refusing nonregular files/links and unstable snapshots."""
    before = path.lstat()
    if not stat.S_ISREG(before.st_mode) or before.st_size > limit:
        raise ValueError("не обычный файл или превышен лимит размера")
    flags = os.O_RDONLY | getattr(os, "O_BINARY", 0) | getattr(os, "O_NOFOLLOW", 0) | getattr(os, "O_NONBLOCK", 0)
    with os.fdopen(os.open(path, flags), "rb") as f:
        opened = os.fstat(f.fileno())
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
    folder_id = directory_identity(folder)
    names = report_names(folder)
    manifest = {"format": "B2S-DS-INTAKE-1", "firmware": "0.3.53",
                "hardware_verdict": "UNTESTED_BY_COLLECTOR", "files": [],
                "issues": [], "receipts_included": note is not None}
    issues = manifest["issues"]
    if not names:
        issues.append("нет файлов отчётов этой версии")
    if len(names) > MAX_FILES:
        issues.append("превышен лимит 4000 файлов; сохранены первые 4000 имён")
    # Record metadata before any report is read, so changes to previously
    # captured files can be detected at the final observed boundary.
    initial = {}
    for path in names[:MAX_FILES]:
        try:
            initial[path.name] = identity(path.lstat())
        except OSError:
            issues.append("не удалось получить начальные сведения о файле: " + path.name)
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
            if path.name not in initial:
                manifest["files"].append({"name": path.name, "status": "not_captured"})
                continue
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
        # The ZIP is outside the source folder. Record new names without
        # reading them; retain bytes already captured for changed/deleted entries.
        verify_capture_boundary(folder, folder_id, names, initial, manifest)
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
