#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline, read-only B2S 0.6.4 report audit. Python 3.9+, standard library."""
import argparse
import hashlib
import json
import os
import stat
import re
import sys
import zipfile
import zlib
from pathlib import Path

NAME = re.compile(r"[BRST]604[0-9]{4}\.(?:TXT|TMP)", re.ASCII)
SIZES = (255,511,512,513,1023,1024,2048,2071,4096,8193)
METRICS = "AUTO_before_report_ms AUTO_NOR_ms AUTO_WRITE_ms ERASE_verified_count READBACK_checked_bytes READBACK_bad_bytes ROM_test_passes SAVE_test_passes".split()
LIMIT = 32768
ANALYZER_REVISION = "QA-21"
INTAKE = "intake_manifest.json"
INTAKE_LIMIT = 4 * 1024 * 1024
RECEIPT = "receipts.txt"
RECEIPTS_LIMIT = 65536

def crc(b):
    return "%08X" % (zlib.crc32(b) & 0xffffffff)

def sample(i):
    prefix = ("B2S SD test T604%04d.TXT\n" % i).encode()
    return prefix + bytes(65+(j+i)%26 for j in range(len(prefix),SIZES[i%10]-11)) + b"REPORT_END\n"

def intake_faults(raw, files, faults, receipt_seen):
    """An intake manifest records collection evidence, never a DS verdict."""
    def warn(key, message):
        faults[key] = faults[key] + " / " + message if key in faults else message

    def unique_fields(pairs):
        obj = {}
        for key, value in pairs:
            if key in obj:
                raise ValueError("повтор поля описи")
            obj[key] = value
        return obj

    try:
        m = json.loads(raw, object_pairs_hook=unique_fields)
        if (not isinstance(m, dict) or m.get("format") != "B2S-DS-INTAKE-1" or
                m.get("firmware") != "0.6.4" or
                m.get("hardware_verdict") != "UNTESTED_BY_COLLECTOR" or
                m.get("capture_status") not in ("CAPTURED", "PARTIAL") or
                not isinstance(m.get("files"), list) or len(m["files"]) > 4000 or
                not isinstance(m.get("issues"), list) or
                not all(isinstance(x, str) for x in m["issues"]) or
                type(m.get("receipts_included")) is not bool):
            raise ValueError("неверная схема описи")
    except (ValueError, TypeError, UnicodeError, RecursionError):
        warn(INTAKE, "неверная опись сборщика")
        return
    if m["receipts_included"] != receipt_seen:
        warn(RECEIPT, "квитанция из описи отсутствует" if m["receipts_included"] else
             "квитанция присутствует вопреки описи")
    if m["capture_status"] == "PARTIAL" or m["issues"]:
        warn(INTAKE, "сборщик зафиксировал неполный сбор отчётов")

    actual = set(files)
    listed = set()
    for entry in m["files"]:
        name = entry.get("name") if isinstance(entry, dict) else None
        if (not isinstance(name, str) or not name.isascii() or
                not NAME.fullmatch(name.upper())):
            warn(INTAKE, "некорректное имя в описи")
            continue
        key = name.upper()
        if key in listed:
            warn(key, "повтор имени в описи")
            continue
        listed.add(key)
        if len(actual | listed) > 4000:
            raise ValueError("Лимит — 4000 файлов отчётов с учётом описи.")
        status = entry.get("status")
        if status == "not_captured":
            files.setdefault(key, None)
            warn(key, "сборщик не смог прочитать файл")
            if key in actual:
                warn(key, "файл присутствует вопреки описи")
            if m["capture_status"] == "CAPTURED":
                warn(INTAKE, "статус CAPTURED противоречит пропуску файла")
        elif status == "captured":
            size, sha = entry.get("bytes"), entry.get("sha256")
            if (type(size) is not int or not 0 <= size <= 32 * 1024 * 1024 or
                    not isinstance(sha, str) or not re.fullmatch(r"[0-9a-f]{64}", sha)):
                warn(key, "некорректный размер или SHA256 в описи")
            data = files.setdefault(key, None)
            if key not in actual:
                warn(key, "файл из описи отсутствует")
            elif data is not None and (len(data) != size or hashlib.sha256(data).hexdigest() != sha):
                warn(key, "размер или SHA256 не совпадает с описью")
        else:
            files.setdefault(key, None)
            warn(key, "неверный статус файла в описи")
    for key in sorted(actual - listed):
        warn(key, "файл отсутствует в описи")
    if not listed and m["capture_status"] == "CAPTURED":
        warn(INTAKE, "пустая опись со статусом CAPTURED")


def directory_reader(path):
    """Return the size and a bounded reader for one ordinary, stable file."""
    try:
        before = path.lstat()
    except OSError:
        return -1, None
    if not stat.S_ISREG(before.st_mode):
        return -1, None

    def identity(info):
        return (info.st_dev, info.st_ino, info.st_mode, info.st_size,
                info.st_mtime_ns, info.st_ctime_ns)

    def read(limit):
        flags = (os.O_RDONLY | getattr(os, "O_BINARY", 0) |
                 getattr(os, "O_NOFOLLOW", 0) | getattr(os, "O_NONBLOCK", 0))
        with os.fdopen(os.open(path, flags), "rb") as f:
            opened = os.fstat(f.fileno())
            if not stat.S_ISREG(opened.st_mode) or identity(opened) != identity(before):
                raise ValueError("файл изменился до чтения")
            data = f.read(limit + 1)
            after = os.fstat(f.fileno())
        if identity(after) != identity(before) or identity(path.lstat()) != identity(before):
            raise ValueError("файл изменился при чтении")
        return data

    return before.st_size, read


def collect(path):
    # Single directory only. Never extract archive paths or follow links.
    files, folders, faults = {}, set(), {}
    total = 0
    intake_seen, intake_data, intake_folder = False, None, ""
    receipt_seen, receipt_folder = False, ""

    def add_intake(name, size, reader):
        nonlocal intake_seen, intake_data, intake_folder
        if intake_seen:
            faults[INTAKE] = "несколько описей сборщика"
            intake_data = None
            return
        intake_seen = True
        intake_folder = name.replace(chr(92), "/").rpartition("/")[0]
        try:
            if not 0 <= size <= INTAKE_LIMIT:
                raise ValueError("размер описи")
            data = reader(INTAKE_LIMIT)
            if len(data) != size:
                raise ValueError("длина описи")
            intake_data = data
        except (OSError, RuntimeError, EOFError, zipfile.BadZipFile, zlib.error, ValueError):
            faults[INTAKE] = "не удалось прочитать опись сборщика"

    def receipt_warn(message):
        faults[RECEIPT] = faults[RECEIPT] + " / " + message if RECEIPT in faults else message

    def add_receipt(name, size, reader):
        nonlocal receipt_seen, receipt_folder
        if receipt_seen:
            receipt_warn("повтор имени квитанции без учёта регистра")
            return
        receipt_seen = True
        receipt_folder = name.replace(chr(92), "/").rpartition("/")[0]
        if size < 0:
            receipt_warn("квитанция не является обычным файлом")
            return
        if size > RECEIPTS_LIMIT:
            receipt_warn("размер квитанции более 64 КиБ")
            return
        try:
            # Read to EOF (including ZIP CRC validation), but do not parse,
            # extract, expose or add receipt contents to the report set.
            data = reader(RECEIPTS_LIMIT)
            if len(data) != size:
                raise ValueError("длина квитанции")
        except (OSError, RuntimeError, EOFError, zipfile.BadZipFile, zlib.error, ValueError):
            receipt_warn("не удалось прочитать квитанцию или проверить ZIP")

    def add(name, size, reader):
        nonlocal total
        folder, _, leaf = name.replace(chr(92),"/").rpartition("/")
        key = leaf.upper()
        if not leaf.isascii() or not NAME.fullmatch(key):
            return
        folders.add(folder)
        if len(folders)>1:
            raise ValueError("Несколько папок с отчётами. Выберите одну.")
        if key in files:
            raise ValueError("Повтор имени без учёта регистра: "+key)
        files[key] = None
        total += max(size, 0)
        if len(files)>4000 or total>32*1024*1024:
            raise ValueError("Лимит — 4000 файлов и 32 МиБ отчётов.")
        if size < 0:
            faults[key]="не обычный файл или не удалось получить сведения о файле"
            return
        if size>LIMIT:
            faults[key]="размер более 32 КиБ"
            return
        try:
            b=reader(LIMIT)
            if len(b)!=size:
                raise ValueError("длина файла изменилась")
            files[key]=b
        except (OSError, RuntimeError, EOFError, zipfile.BadZipFile, zlib.error, ValueError):
            faults[key]="не удалось прочитать файл или проверить ZIP"
    if path.is_dir():
        for p in path.iterdir():
            is_intake = p.name.lower() == INTAKE
            is_receipt = p.name.lower() == RECEIPT
            if not is_intake and not is_receipt and not (p.name.isascii() and NAME.fullmatch(p.name.upper())):
                continue
            size, reader = directory_reader(p)
            # The name itself is evidence even when lstat fails or the
            # entry is a directory, link or special file.
            (add_intake if is_intake else add_receipt if is_receipt else add)(p.name, size, reader)
    else:
        with zipfile.ZipFile(path) as z:
            for item in z.infolist():
                normalized = item.filename.replace(chr(92), "/")
                name = normalized.rstrip("/")
                leaf = name.rpartition("/")[2]
                is_intake = leaf.lower() == INTAKE
                is_receipt = leaf.lower() == RECEIPT
                if not is_intake and not is_receipt and not (leaf.isascii() and NAME.fullmatch(leaf.upper())):
                    continue
                mode = stat.S_IFMT(item.external_attr >> 16) if item.create_system == 3 else 0
                ordinary = (not normalized.endswith("/") and not item.is_dir() and
                            not (item.external_attr & 0x10) and mode in (0, stat.S_IFREG))

                def read(limit):
                    with z.open(item) as f:
                        return f.read(limit + 1)

                (add_intake if is_intake else add_receipt if is_receipt else add)(
                    name, item.file_size if ordinary else -1, read)
    if receipt_seen and ((folders and receipt_folder not in folders) or
                         (intake_seen and receipt_folder != intake_folder)):
        receipt_warn("квитанция в другой папке архива")
    if intake_seen:
        if folders and intake_folder not in folders:
            faults[INTAKE] = "опись в другой папке архива"
        elif intake_data is not None:
            intake_faults(intake_data, files, faults, receipt_seen)
    if not files and not intake_seen:
        raise ValueError("Не найдены B604, R604, S604 или T604. Выберите папку с TXT версии 0.6.4 или ZIP.")
    return files,faults

def manifest(files, read_errors, errors):
    """Fingerprint exact bytes read, including empty and malformed files."""
    result={}
    for name,data in sorted(files.items()):
        item=dict(status="unreadable" if data is None else "read")
        if data is not None:
            item.update(bytes=len(data),crc32=crc(data),sha256=hashlib.sha256(data).hexdigest())
        if name in read_errors: item["read_error"]=read_errors[name]
        if name in errors: item["finding"]=errors[name]
        result[name]=item
    return result

def receipt_status(files,name,size,checksum):
    if name not in files: return "missing"
    data=files[name]
    if data is None: return "unreadable"
    if len(data)!=int(size) or crc(data)!=checksum: return "mismatch"
    return "match"

def save_summary(path,result):
    """Explicitly requested export. Never overwrite an existing file."""
    path=Path(path)
    if path.suffix.lower()!=".json":
        raise ValueError("Имя сводки должно заканчиваться на .json.")
    # Serialize first, so validation failures cannot create an empty destination.
    content=json.dumps(result,ensure_ascii=False,sort_keys=True,indent=2)+"\n"
    with path.open("x",encoding="utf-8",newline="\n") as f:
        f.write(content)

def parse(b):
    if re.search(rb"[\x00-\x09\x0b-\x1f\x7f]",b):
        raise ValueError("недопустимый управляющий байт в отчёте")
    if not b.startswith(b"Burn2Slot Enhanced v0.6.4 EXPERIMENTAL\n"):
        raise ValueError("неверный заголовок")
    tail=re.search(rb"\nBODY_CRC32=([A-F0-9]{8})\nREPORT_END\n\Z",b)
    if not tail or b.count(b"\nBODY_CRC32=")!=1 or b.count(b"\nREPORT_END\n")!=1:
        raise ValueError("обрыв или неверное окончание")
    if crc(b[:tail.start()+1])!=tail[1].decode():
        raise ValueError("не совпадает CRC тела")
    d={}
    for line in b[:tail.start()].split(b"\n"):
        k,sep,v=line.partition(b"=")
        if sep and re.fullmatch(rb"[A-Za-z0-9_]+",k):
            key=k.decode()
            if key in d:
                raise ValueError("повтор поля "+key[:48])
            d[key]=v.decode("utf-8","replace")
    if not d.get("SESSION_mode"):
        raise ValueError("нет SESSION_mode")
    return d

def manual_nor_evidence(d):
    """Check observable canProgram/canTestNor evidence, not hardware or authenticity."""
    missing=[]
    def require(condition, field):
        if not condition:
            missing.append(field)
    def number(value):
        if re.fullmatch(r"[0-9]{1,10}",value) and int(value)<=0xffffffff:
            return int(value)
        return None
    def n(field):
        return number(d.get(field,""))
    def equal(fields):
        for field,value in fields.items():
            require(d.get(field)==value,field)
    equal(dict(command_probe="1",restored="1",ID_match="1",CFI_valid="1",
               CFI_command_set="0002",CFI_stride="1",profile_matches="1",
               capacity_uncertain="0",ROM_RTC_hint="0",compatibility="ROM/SAVE fit",
               ROM_test_attempted="1",ROM_test_passed="1",ROM_test_bad_bytes="0",
               ROM_test_bad_bits="0"))
    # probeGroup is not serialized: only driver/encoding agreement is observable.
    driver=d.get("NOR_driver")
    require(driver in ("AMD direct","AMD swap D0/D1"),"NOR_driver")
    require((driver,d.get("CFI_encoding")) in
            (("AMD direct","0"),("AMD swap D0/D1","1")),"CFI_encoding")
    physical,limit,profile=n("CFI_bytes"),n("ROM_limit"),n("profile_min")
    require(physical is not None and 0<physical<=32*1024*1024,"CFI_bytes")
    require(profile is not None and profile>0,"profile_min")
    require(limit is not None and limit>0 and physical is not None and
            profile is not None and limit<=min(physical,profile),"ROM_limit")
    region=re.fullmatch(r"([0-9]{1,10}) x ([0-9]{1,10})",d.get("CFI_region_0",""))
    require({k for k in d if k.startswith("CFI_region_")}=={"CFI_region_0"},"CFI_regions")
    count,sector=(number(region[1]),number(region[2])) if region else (None,None)
    require(count is not None and count>0 and sector is not None and
            4096<=sector<=512*1024 and not (sector&(sector-1)) and
            count*sector==physical and limit is not None and limit%sector==0,"CFI_region_0")
    require(limit is not None and n("ROM_test_bytes")==limit,"ROM_test_bytes")
    size=n("ROM_file_bytes")
    require(size is not None and limit is not None and 0<size<=limit,"ROM_file_bytes")
    # norWindowSafe uses physical CFI bytes, not the (possibly reduced) ROM limit.
    if physical==32*1024*1024:
        kind,save=d.get("SAVE_type"),n("SAVE_bytes")
        raw=d.get("SAVE_raw_id")
        parallel=((kind=="SRAM/FRAM" and save is not None and 256<=save<=65536 and
                   not (save&(save-1)) and raw=="0000") or
                  (kind=="FLASH 64 KiB" and save==65536 and raw in ("BFD4","C21C","321B")) or
                  (kind=="FLASH 128 KiB" and save==131072 and raw in ("C209","6213")))
        require(parallel,"SAVE_type/bytes/raw_id")
        equal(dict(SAVE_tested="1",SAVE_test_attempted="1",SAVE_test_passed="1",
                   SAVE_test_bad_bytes="0",SAVE_test_bad_bits="0"))
        require(save is not None and n("SAVE_test_bytes")==save,"SAVE_test_bytes")
    return missing

def audit(path, expected=None, expected_suite=None, suite_bytes=None, suite_crc=None, y_bytes=None, y_crc=None, *, _snapshot=None):
    expected_suite=(expected_suite or "").strip().upper()
    suite_bytes="" if suite_bytes is None else str(suite_bytes).strip()
    suite_crc=(suite_crc or "").strip().upper()
    if expected_suite and not re.fullmatch(r"S604[0-9]{4}\.TXT",expected_suite):
        raise ValueError("Укажите имя S604xxxx.TXT с экрана A.")
    if (suite_bytes or suite_crc) and not expected_suite:
        raise ValueError("Для размера или CRC укажите имя S с экрана A.")
    if suite_bytes and not re.fullmatch("[1-9][0-9]{0,9}",suite_bytes):
        raise ValueError("Укажите размер S в байтах целым положительным числом.")
    if suite_crc and not re.fullmatch("[0-9A-F]{8}",suite_crc):
        raise ValueError("CRC32 файла S должна содержать 8 шестнадцатеричных цифр.")
    files,read_errors=collect(Path(path)) if _snapshot is None else _snapshot
    errors=dict(read_errors)
    if expected:
        expected=expected.upper()
        if not re.fullmatch(r"B604[0-9]{4}\.TXT",expected):
            raise ValueError("Укажите имя B604xxxx.TXT с экрана Y.")
    y_bytes="" if y_bytes is None else str(y_bytes).strip()
    y_crc=(y_crc or "").strip().upper()
    if y_bytes or y_crc:
        if not expected or not re.fullmatch("[1-9][0-9]{0,9}",y_bytes) or not re.fullmatch("[0-9A-F]{8}",y_crc):
            raise ValueError("Для сверки Y нужны имя B604xxxx.TXT, размер в байтах и 8 цифр CRC32 (0–9, A–F).")
    y_checks={}
    reports,notes,details={},[],{}
    def issue(k,msg):
        errors[k]=errors[k]+" / "+msg if k in errors else msg
    def num(k):
        return int(k[4:8])
    pairs=set() # visible attempts, including TMP reservations
    txt_pairs=set()
    suites=[]
    suite_attempts=[]
    batches=set()
    for k,b in sorted(files.items()):
        canonical=k[:-3]+"TXT"
        if k[0] in "BR": pairs.add(num(k))
        if k[0]=="S": suite_attempts.append(canonical)
        if k[0]=="T": batches.add(num(k)//10)
        if k.endswith(".TMP"):
            issue(k,"остался временный файл")
            # Even an intact body in TMP cannot prove final TXT creation.
            issue(canonical,"есть связанный TMP; попытка сохранения не подтверждена" if canonical in files
                  else "нет итогового TXT для временного файла")
            continue
        if k[0] in "BR": txt_pairs.add(num(k))
        if k[0]=="S": suites.append(k)
        if b is None: continue
        if not b:
            issue(k,"пустой файл")
            continue
        if k[0]=="T":
            if b!=sample(num(k)): issue(k,"содержимое T не совпадает с эталоном")
            continue
        details[k]={"bytes":len(b),"crc32":crc(b)}
        # Preserve role evidence even when the footer has been lost.
        if k.startswith("S") and b"\nSESSION_mode=review\n" in b:
            issue(k,"вместо серии S найдены данные повторной сверки Y")
            if b"\nPREVIOUS_report="+k.encode("ascii")+b"\n" in b:
                issue(k,"внутри Y есть ссылка на этот же S")
        try:
            d=parse(b)
        except ValueError as e:
            issue(k,str(e))
            continue
        reports[k]=d
        details[k]["txt_integrity"]="PASS"
        mode=d["SESSION_mode"]
        details[k]["mode"]=mode[:32]
        dashboard=mode in ("suite_read","suite_write","review","compare","quick_write")
        copy_marked=any(key in d for key in ("REPORT_export","REPORT_initial"))
        initial=d.get("REPORT_initial")
        copy_valid=bool(copy_marked and k[0] in "BR" and d.get("REPORT_export")=="copy" and
                        initial in ("PASS","FAIL") and
                        (d.get("SESSION_REPORT")==initial if dashboard else "SESSION_REPORT" not in d))
        if copy_marked:
            details[k]["report_copy"]=True
            details[k]["report_copy_valid"]=copy_valid
            if not copy_valid:
                issue(k,"некорректная роль повторного отчёта")
            else:
                details[k]["report_initial"]=initial
                outcome=d.get("SESSION_checks",d.get("MANUAL_result",d.get("SESSION_FILE_READ")))
                if outcome in ("PASS","FAIL","CANCELLED"):
                    details[k]["report_operation"]=outcome
                if initial=="FAIL" and d.get("SESSION_REPORT")!="FAIL":
                    issue(k,"первичное сохранение отчёта завершилось ошибкой")
        if dashboard and not copy_valid and d.get("SESSION_REPORT")!="RUNNING":
            issue(k,"неверное состояние первичной квитанции TXT")
        # Only expose bounded fields needed for cross-series analysis.
        for field,pattern in (("ROM_file_bytes",r"[0-9]{1,10}"),("ROM_crc",r"[0-9A-F]{8}"),
                              ("SESSION_SD_last",r"T604[0-9]{3}9\.TXT"),
                              ("PREVIOUS_report",r"S604[0-9]{4}\.TXT")):
            value=d.get(field,"")
            if re.fullmatch(pattern,value):
                details[k][field]=value
        for field in ("SESSION_SD_ms","AUTO_before_report_ms"):
            value=d.get(field,"")
            if re.fullmatch(r"[0-9]{1,10}",value) and int(value)<=0xffffffff:
                details[k][field]=int(value)
        cache=d.get("SD_cache_mode")
        if cache not in ("default","bypass"):
            issue(k,"неверный режим кэша DVM")
        else:
            details[k]["sd_cache_mode"]=cache
            if cache=="bypass" and mode in ("suite_write","quick_write","manual_write"):
                issue(k,"запись в диагностическом режиме запрещена")
        if any(key.startswith("NOR_PREP_") for key in d):
            keys=("erase_ms","blank_ms","mark_ms","verify_ms","other_ms","total_ms","verified_erases")
            status=d.get("NOR_PREP_status")
            raw=[d.get("NOR_PREP_"+key,"") for key in keys]
            if (status not in ("complete","failed","cancelled") or
                not all(re.fullmatch("[0-9]{1,10}",v) and int(v)<=0xffffffff for v in raw) or
                sum(map(int,raw[:5]))!=int(raw[5])):
                issue(k,"неполные или противоречивые замеры NOR")
            else:
                details[k]["nor_prep"]=dict(zip(keys,map(int,raw)),status=status)
        if k[0]=="S":
            if mode not in ("suite_read","suite_write"):
                issue(k,"неверный режим серии")
            if d.get("SESSION_REPORT")!="RUNNING":
                issue(k,"S должен содержать SESSION_REPORT=RUNNING до квитанции")
        close_state=d.get("SESSION_SOURCE_CLOSE")
        close_error=d.get("SESSION_SOURCE_CLOSE_errno","")
        if not ((close_state in ("PASS","SKIP") and close_error=="0") or
                (close_state=="FAIL" and re.fullmatch(r"[1-9][0-9]{0,9}",close_error) and int(close_error)<=2147483647)):
            issue(k,"некорректный статус закрытия ROM")
        elif close_state=="FAIL":
            issue(k,"ошибка закрытия ROM")
        init=d.get("SAVE_INIT_result")
        init_stop=d.get("SAVE_INIT_stop")
        if (init not in ("PASS","FAIL","SKIP","CANCELLED") or init_stop not in ("0","1") or
                (init=="SKIP" and init_stop!="0") or (init=="CANCELLED" and init_stop!="1")):
            issue(k,"некорректный статус очистки SAVE")
        elif init=="FAIL":
            issue(k,"ошибка очистки SAVE")
        elif init=="CANCELLED":
            issue(k,"очистка EEPROM остановлена; SAVE может быть неполным")
        elif init_stop=="1":
            issue(k,"отмена после очистки SAVE")
        if init!="SKIP" and d.get("SAVE_type") in ("EEPROM 512 B","EEPROM 8 KiB"):
            size=512 if d["SAVE_type"]=="EEPROM 512 B" else 8192
            written=d.get("EEPROM_INIT_written_bytes","")
            verified=d.get("EEPROM_INIT_verified_bytes","")
            if not (d.get("SAVE_bytes")==str(size) and
                    re.fullmatch(r"0|[1-9][0-9]{0,3}",written) and
                    re.fullmatch(r"0|[1-9][0-9]{0,3}",verified) and
                    0<=int(verified)<=int(written)<=size and
                    int(written)%8==0 and int(verified)%8==0 and
                    (not int(verified) or int(written)==size) and
                    ((init=="PASS")== (int(verified)==size))):
                issue(k,"некорректные счётчики очистки EEPROM")
        elif "EEPROM_INIT_written_bytes" in d or "EEPROM_INIT_verified_bytes" in d:
            issue(k,"неожиданные счётчики очистки EEPROM")
        if d.get("SESSION_checks")=="FAIL":
            issue(k,"в отчёте зафиксирован сбой проверки")
        if d.get("SESSION_REPORT")=="FAIL":
            issue(k,"первичное сохранение отчёта завершилось ошибкой")
        if mode=="manual_write":
            # Manual-only result. A valid footer and identical B/R do not
            # establish success of the operation or independent readback.
            rom_result=d.get("MANUAL_ROM_result")
            outcome=d.get("MANUAL_result")
            stop=d.get("MANUAL_stop")
            details[k].update(manual_rom=rom_result,manual_result=outcome,manual_stop=stop)
            no_save=d.get("ROM_save")=="None"
            valid=(rom_result in ("PASS","FAIL","CANCELLED","SKIP") and
                   outcome in ("PASS","FAIL","CANCELLED") and stop in ("0","1") and
                   d.get("ROM_program_verified")==("1" if outcome=="PASS" else "0") and
                   d.get("ROM_test_passed")==("1" if outcome=="PASS" else "0") and
                   (rom_result=="SKIP")== (close_state=="SKIP") and
                   (rom_result=="PASS" and close_state=="PASS" or init=="SKIP") and
                   (not no_save or init=="SKIP") and
                   (rom_result!="CANCELLED" or stop=="1") and
                   (init_stop!="1" or stop=="1") and
                   (init=="SKIP" or init_stop==stop))
            if outcome=="PASS":
                valid=valid and (rom_result=="PASS" and close_state=="PASS" and stop=="0" and
                                 init==("SKIP" if no_save else "PASS") and init_stop=="0")
                missing=manual_nor_evidence(d)
                if missing:
                    valid=False
                    issue(k,"противоречивый допуск NOR: "+", ".join(missing))
            elif outcome=="CANCELLED":
                valid=valid and (stop=="1" and rom_result in ("PASS","CANCELLED") and
                                 close_state=="PASS" and init!="FAIL")
            elif outcome=="FAIL":
                valid=valid and (rom_result in ("SKIP","FAIL") or close_state=="FAIL" or init=="FAIL")
            if not valid:
                details[k]["manual_consistent"]=False
                issue(k,"противоречивый результат ручной записи")
            else:
                details[k]["manual_consistent"]=True
                if outcome=="FAIL":issue(k,"ручная запись завершилась ошибкой")
                elif outcome=="CANCELLED":issue(k,"ручная запись отменена")
            # Independent readback remains a separate operation.
            continue
        if any(key in d for key in ("MANUAL_ROM_result","MANUAL_result","MANUAL_stop")):
            issue(k,"поля ручной записи вне ручного сеанса")
        if mode not in ("suite_read","suite_write","review","compare","quick_write"):
            notes.append(k+" — проверена только целостность TXT")
            continue
        # RUNNING is expected: the receipt is produced after this snapshot.
        checks=dict(SESSION_SOURCE_CLOSE="PASS",SESSION_SOURCE_CLOSE_errno="0",SESSION_checks="PASS",SESSION_FILE_READ="PASS",SESSION_READBACK="PASS",restored="1",
                    READBACK_attempted="1",READBACK_passed="1",READBACK_complete="1",
                    READBACK_first_bad="FFFFFFFF",READBACK_bad_bytes="0")
        write=mode.endswith("_write")
        rom_only=write and d.get("ROM_save")=="None"
        # QA-11: an independent readback must not claim an SD suite,
        # a new ROM program operation, or its own already-written receipt.
        # Prior NOR/SAVE diagnostics may legitimately remain in Cart.
        if mode=="compare":
            details[k]["compare_result"]=d.get("SESSION_checks") if d.get("SESSION_checks") in ("PASS","FAIL") else "UNKNOWN"
            checks.update(ROM_program_verified="0",SESSION_REPORT=initial if copy_valid else "RUNNING",
                          SESSION_SD_attempted="0",SESSION_SD_passed="0",SESSION_SD_created="0",
                          SESSION_SD_rechecked="0",SESSION_SD_ms="0",SESSION_SD_last="",
                          SESSION_SD_stage="not run",SESSION_SD_error="0")
            if any(key.startswith("PREVIOUS_") for key in d):
                issue(k,"ссылка на прошлую серию вне Y")
            if any(key in d for key in ("EEPROM_INIT_written_bytes","EEPROM_INIT_verified_bytes")):
                issue(k,"счётчики EEPROM вне инициализации SAVE")
            if d.get("SESSION_checks")=="PASS":
                checks["READBACK_reason"]="all source bytes match"
        # REL-04/QA-10: require the same raw NOR/SAVE evidence for a
        # successful standalone quick write as for the A/X receipt.
        if mode=="quick_write":
            details[k]["quick_result"]=d.get("SESSION_checks") if d.get("SESSION_checks") in ("PASS","FAIL") else "UNKNOWN"
        if mode in ("suite_read","suite_write") or (mode=="quick_write" and d.get("SESSION_checks")=="PASS"):
            active="1" if write else "0"
            tested="1" if write and not rom_only else "0"
            checks.update(ROM_program_verified=active,ROM_test_attempted=active,ROM_test_passed=active,
                          SAVE_test_attempted=tested,SAVE_test_passed=tested,SAVE_tested=tested)
            if "EEPROM_INIT_written_bytes" in d or "EEPROM_INIT_verified_bytes" in d:
                issue(k,"счётчики ручной EEPROM в серии")
            if not write or rom_only:
                checks.update(SAVE_type="Unknown",SAVE_bytes="0",SAVE_test_bytes="0")
            if write:
                limit=d.get("ROM_limit","")
                size=d.get("ROM_file_bytes","")
                checks.update(ROM_RTC_hint="0",capacity_uncertain="0",ROM_test_bytes=limit,
                              ROM_test_bad_bytes="0",ROM_test_bad_bits="0")
                if not (re.fullmatch("[0-9]{1,10}",limit) and re.fullmatch("[0-9]{1,10}",size)
                        and int(size)<=int(limit)<=33554432 and (not rom_only or int(limit)<33554432)):
                    issue(k,"некорректная ёмкость NOR")
                if not rom_only:
                    need=d.get("ROM_save_bytes","")
                    found=d.get("SAVE_bytes","")
                    checks.update(ROM_save="SRAM/FRAM",SAVE_type="SRAM/FRAM",SAVE_test_bytes=found,
                                  SAVE_test_bad_bytes="0",SAVE_test_bad_bits="0")
                    if not (all(re.fullmatch("[0-9]{1,10}",x) and 256<=int(x)<=65536 and
                                not (int(x)&(int(x)-1)) for x in (need,found)) and int(need)<=int(found)):
                        issue(k,"некорректная ёмкость SRAM")
        # QA-12: current read-only evidence is distinct from PREVIOUS_*
        # metrics in a Y linked to a written X. Keep those historical
        # metrics intact; reject active fields in the fresh A/Y snapshot.
        if mode in ("suite_read","review"):
            checks.update(
                command_probe="0",
                ROM_program_verified="0",
                ROM_full_test="0",
                ROM_test_attempted="0",
                ROM_test_passed="0",
                ROM_test_bytes="0",
                ROM_test_passes="0",
                ROM_test_bad_bytes="0",
                ROM_test_bad_bits="0",
                ROM_test_first_bad="FFFFFFFF",
                ROM_test_mirror="0",
                ROM_test_reason="not tested",
                ROM_elapsed_ms="0",
                SAVE_type="Unknown",
                SAVE_bytes="0",
                SAVE_tested="0",
                SAVE_test_attempted="0",
                SAVE_test_passed="0",
                SAVE_test_bytes="0",
                SAVE_test_passes="0",
                SAVE_test_bad_bytes="0",
                SAVE_test_bad_bits="0",
                SAVE_test_first_bad="FFFFFFFF",
                SAVE_test_mirror="0",
                SAVE_test_reason="not tested",
                SAVE_elapsed_ms="0",
                WRITE_probe="not attempted",
                WRITE_mode="not started",
                WRITE_fallback="none",
                WRITE_fallback_sector="FFFFFFFF",
                WRITE_elapsed_ms="0",
                SAVE_mode="not attempted",
                SAVE_quick_bad_bytes="0",
                SAVE_quick_first_bad="FFFFFFFF",
                SAVE_full_attempted="0",
                SAVE_repeat_passed="0",
                NOR_marker_base_word="0",
                NOR_first_pass_skipped="0",
                NOR_disjoint_markers="0",
                NOR_second_pass_no_erase="0",
                ERASE_verified_count="0",
                ERASE_verified_ms="0",
                ERASE_verified_KiBs="0",
                WRITE_effective_KiBs="0",
                AUTO_DETECT_ms="0",
                AUTO_CHECK_ms="0",
                AUTO_SAVE_ms="0",
                AUTO_NOR_ms="0",
                AUTO_WRITE_ms="0",
                AUTO_VERIFY_ms="0",
                AUTO_INIT_ms="0",
            )
            if any(key.startswith("NOR_PREP_") for key in d):
                issue(k,"подготовка NOR в отчёте только чтения")
            if mode=="suite_read" and any(key.startswith("PREVIOUS_") for key in d):
                issue(k,"ссылка Y в отчёте серии A")
        if rom_only:
            checks.update(ROM_save_bytes="0",ROM_save_source="CRC32+length database",ROM_RTC_hint="0",
                          SAVE_test_attempted="0",SAVE_test_passed="0",SAVE_tested="0",
                          ROM_program_verified="1",capacity_uncertain="0")
            limit=d.get("ROM_limit","")
            size=d.get("ROM_file_bytes","")
            if not (re.fullmatch("[0-9]{1,10}",limit) and re.fullmatch("[0-9]{1,10}",size) and int(size)<=int(limit)<33554432):
                issue(k,"ограничение NOR для игры без SAVE")
        checks.update(SAVE_INIT_result="PASS" if write and not rom_only else "SKIP",SAVE_INIT_stop="0")
        size=d.get("ROM_file_bytes","")
        rom=d.get("ROM_crc","")
        if not re.fullmatch("[0-9]{1,10}",size) or not 192<=int(size)<=33554432 or not re.fullmatch("[0-9A-F]{8}",rom):
            issue(k,"неверная длина или CRC ROM")
        for part in ("expected","checked"): checks["READBACK_"+part+"_bytes"]=size
        for part in ("expected","file","cart"): checks["READBACK_"+part+"_crc"]=rom
        for stage in "DETECT FILE_CHECK SAVE NOR WRITE VERIFY INIT".split():
            checks["SESSION_"+stage]="PASS" if write and not (rom_only and stage in ("SAVE","INIT")) else "SKIP"
        if mode in ("suite_read","suite_write","review"):
            review=mode=="review"
            timing=d.get("SESSION_SD_ms","")
            if not re.fullmatch("[0-9]{1,10}",timing) or int(timing)>0xffffffff:
                issue(k,"неверное время теста SD")
            checks.update(CLOCK_ok="1",SESSION_SD_attempted="1",SESSION_SD_passed="1",SESSION_SD_error="0",
                          SESSION_SD_created="0" if review else "10",SESSION_SD_rechecked="10",
                          SESSION_SD_stage="previous batch verified" if review else "verified")
            last=d.get("SESSION_SD_last","")
            if re.fullmatch(r"T604[0-9]{3}9\.TXT",last):
                batches.add(num(last)//10)
            else: issue(k,"нет корректной ссылки на десятку T")
            if review:
                checks.update(PREVIOUS_valid="1",PREVIOUS_source_matches="1",PREVIOUS_checks="PASS",
                              PREVIOUS_rom_bytes=size,PREVIOUS_rom_crc=rom)
            else:
                for field in METRICS:
                    v=d.get(field,"")
                    if not re.fullmatch("[0-9]{1,10}",v) or int(v)>0xffffffff:
                        issue(k,"неверный показатель "+field)
                        break
        bad=[field for field,value in checks.items() if d.get(field)!=value]
        if bad: issue(k,"проверить поля "+", ".join(bad[:4]))
        if mode=="quick_write":
            details[k]["quick_consistent"]=details[k]["quick_result"]=="PASS" and k not in errors
        if mode=="compare":
            info=details[k]
            info["compare_consistent"]=info["compare_result"]=="PASS" and k not in errors
            # Distinguish observed differences from a failed/incomplete file
            # read. Never infer a mismatch from a generic FAIL or CRC alone.
            if info["compare_result"]=="FAIL":
                if close_state=="FAIL":
                    info["compare_detail"]="source_close"
                elif d.get("SESSION_FILE_READ")=="FAIL":
                    info["compare_detail"]="source_read"
                else:
                    count=d.get("READBACK_bad_bytes","")
                    first=d.get("READBACK_first_bad","")
                    if (re.fullmatch(r"[0-9]{1,10}",size) and 192<=int(size)<=33554432 and
                        re.fullmatch(r"[0-9A-F]{8}",rom) and re.fullmatch(r"[0-9A-F]{8}",d.get("READBACK_cart_crc","")) and
                        re.fullmatch(r"[1-9][0-9]{0,9}",count) and re.fullmatch(r"[0-9A-F]{8}",first) and
                        int(first,16)<int(size) and int(count)<=int(size)-int(first,16) and
                        all(d.get(field)==value for field,value in
                            dict(SESSION_FILE_READ="PASS",SESSION_READBACK="FAIL",SESSION_SOURCE_CLOSE="PASS",
                                 SESSION_SOURCE_CLOSE_errno="0",restored="1",READBACK_attempted="1",
                                 READBACK_complete="1",READBACK_passed="0",READBACK_expected_bytes=size,
                                 READBACK_checked_bytes=size,READBACK_expected_crc=rom,READBACK_file_crc=rom,
                                 READBACK_reason="ROM differs").items())):
                        info.update(compare_detail="different",compare_bad_bytes=int(count),compare_first_bad=first)
                    else:
                        info["compare_detail"]="incomplete"
    for batch in sorted(batches):
        for i in range(batch*10,batch*10+10):
            key="T604%04d.TXT"%i
            if key not in files: issue(key,"нет файла T")
    for k,d in reports.items():
        if d["SESSION_mode"]!="review": continue
        ref=d.get("PREVIOUS_report","")
        if not re.fullmatch(r"S604[0-9]{4}\.TXT",ref) or ref not in reports:
            issue(k,"связанный отчёт S отсутствует или повреждён")
            continue
        s=reports[ref]
        if ref in errors or s.get("SESSION_SD_last")!=d.get("SESSION_SD_last") or any(
            d.get(a)!=s.get(b) for a,b in [("ROM_crc","ROM_crc"),("ROM_file_bytes","ROM_file_bytes"),
            ("PREVIOUS_mode","SESSION_mode"),("PREVIOUS_SD_cache_mode","SD_cache_mode")]+[("PREVIOUS_"+x,x) for x in METRICS]):
            issue(k,"данные Y не согласуются с "+ref)
    highest_s=max(suites,default="")
    highest_s_attempt=max(suite_attempts,default="")
    selected_s=expected_suite or highest_s_attempt
    if highest_s_attempt!=highest_s:
        notes.append("Более поздняя видимая попытка S: "+highest_s_attempt+
                     ". Старшая S в TXT не подставляется автоматически вместо неё.")
    suite_selection="explicit_a" if expected_suite else "highest"
    # An explicit Y identifies one operation, not the highest S in the
    # archive. Derive only its own source, never fall back to another S.
    # With a screen receipt, an intact candidate must match its bytes/CRC.
    # Without a screen receipt, conflicting B/R links remain ambiguous.
    # Parsed repeat exports cannot supply an original Y reference.
    if expected and not expected_suite:
        links=set()
        for key in (expected,"R"+expected[1:]):
            d=reports.get(key,{})
            ref=d.get("PREVIOUS_report","")
            if (d.get("SESSION_mode")=="review" and d.get("SESSION_REPORT")=="RUNNING" and
                not details.get(key,{}).get("report_copy") and
                d.get("PREVIOUS_valid")=="1" and d.get("PREVIOUS_source_matches")=="1" and
                d.get("PREVIOUS_checks")=="PASS" and d.get("PREVIOUS_mode") in ("suite_read","suite_write") and
                re.fullmatch(r"S604[0-9]{4}\.TXT",ref) and
                (not y_crc or receipt_status(files,key,y_bytes,y_crc)=="match")):
                links.add(ref)
        selected_s=next(iter(links)) if len(links)==1 else ""
        suite_selection="linked_y" if selected_s else "unresolved_y"
        if selected_s:
            notes.append("Серия S определена по PREVIOUS_report указанного Y: "+selected_s+
                         ". Это ссылка отчёта, а не сверка с экраном A.")
            if selected_s not in files:
                issue(selected_s,"нет связанного файла S")
            if highest_s and highest_s!=selected_s:
                notes.append("Старшая S в папке — "+highest_s+". Вместо связанной серии она не подставляется.")
        elif len(links)>1:
            notes.append("В выбранной паре Y разные ссылки на S; автоматически выбрать серию нельзя.")
    if expected_suite:
        if selected_s not in files:
            issue(selected_s,"нет файла с экрана A")
        elif files[selected_s] is not None:
            data=files[selected_s]
            if suite_bytes and len(data)!=int(suite_bytes):
                issue(selected_s,f"размер {len(data)} Б, на экране A {suite_bytes} Б")
            if suite_crc and crc(data)!=suite_crc:
                issue(selected_s,f"CRC32 {crc(data)}, на экране A {suite_crc}")
        if highest_s and highest_s!=selected_s:
            notes.append("Выбрана серия с экрана A. Старшая S в папке — "+highest_s)
    latest="B604%04d.TXT"%max(txt_pairs) if txt_pairs else ""
    latest_attempt="B604%04d.TXT"%max(pairs) if pairs else ""
    if latest_attempt!=latest:
        notes.append("Более поздняя видимая попытка B/R: "+latest_attempt+
                     ". Старшая пара TXT не подставляется автоматически вместо неё.")
    target=expected or latest_attempt
    # Re-exported B/R is independent of the original role, even for A/X/Y.
    # With explicit A/Y inputs, no re-export can serve as a fresh receipt Y.
    candidates=(target,"R"+target[1:]) if target and not expected and not expected_suite else ()
    selected_copy=next((k for k in candidates if details.get(k,{}).get("report_copy_valid")),"")
    standalone_mode=(reports[selected_copy]["SESSION_mode"] if selected_copy else
                     next((reports[k]["SESSION_mode"] for k in candidates
                           if k in reports and reports[k]["SESSION_mode"] in ("manual_write","quick_write","compare")),""))
    if standalone_mode:
        label=("повторного отчёта" if selected_copy else
               {"manual_write":"ручной записи","quick_write":"автоматической записи","compare":"самостоятельной сверки ROM"}[standalone_mode])
        notes.append("Выбрана пара "+label+". Сверка Y не подтверждается этим отчётом.")
        if selected_copy or standalone_mode=="compare":
            selected_s="" # old S is audited, but not the copy's receipt
        suite_selection="standalone"
    if expected: pairs.add(num(expected))
    for i in sorted(pairs):
        b,r=("B604%04d.TXT"%i,"R604%04d.TXT"%i)
        for k in (b,r):
            if k not in files: issue(k,"файл пары отсутствует")
        if b in reports and r in reports and files[b]!=files[r]:
            issue(b,"пара различается с "+r)
            issue(r,"пара различается с "+b)
        if b==target:
            for key in (b,r):
                if y_crc:
                    data=files.get(key)
                    if data is None:
                        y_checks[key]="unreadable" if key in files else "missing"
                    else:
                        bad=[]
                        if len(data)!=int(y_bytes): bad.append("размер")
                        if crc(data)!=y_crc: bad.append("CRC32")
                        y_checks[key]="mismatch" if bad else "match"
                        if bad: issue(key,"расхождение с экраном Y ("+", ".join(bad)+")")
                d=reports.get(key)
                if d is None: continue
                if standalone_mode:
                    if d["SESSION_mode"]!=standalone_mode or bool(details.get(key,{}).get("report_copy_valid"))!=bool(selected_copy):
                        issue(key,"другая роль в самостоятельной паре")
                elif d["SESSION_mode"]!="review" or details.get(key,{}).get("report_copy"):
                    issue(key,"пара не подтверждает повторную сверку Y")
                elif selected_s and d.get("PREVIOUS_report")!=selected_s:
                    issue(key,"Y ссылается на другую серию, ожидается "+selected_s)
        for k,other in ((b,r),(r,b)):
            if k in errors and other in reports and other not in errors:
                notes.append(other+" — целая копия для "+k+". Сохраните её отдельно.")
    if y_checks:
        matched=[key for key,value in y_checks.items() if value=="match"]
        if len(matched)==2 and files[matched[0]]!=files[matched[1]]:
            notes.append("Обе копии совпали с экраном Y, но различаются побайтно. Выбрать копию нельзя.")
        elif matched:
            notes.append("Размер и CRC32 с экрана Y совпали у " + ", ".join(matched) +
                         ". Отдельно проверьте замечания к содержимому.")
        else:
            notes.append("Совпадение с экраном Y не подтверждено ни для одной копии.")
    if target and selected_s and not standalone_mode:
        source=details.get(selected_s,{}).get("sd_cache_mode")
        modes={details.get(key,{}).get("sd_cache_mode") for key in (target,"R"+target[1:])}
        if source and any(m and m!=source for m in modes):
            notes.append("A и Y выполнены с разным режимом кэша DVM. Учитывайте это при сравнении.")
    if not selected_s and not standalone_mode:
        issue("S604","не удалось определить серию A по указанному Y; укажите имя S с экрана A"
              if suite_selection=="unresolved_y" else "нет отчёта серии A")
    if not target: issue("B604/R604","нет пары после Y")
    if expected and latest_attempt and expected!=latest_attempt:
        notes.append("Выбран номер с экрана Y, старший видимый номер отличается.")
    # The per-file verdict is not a verdict for the B/R pair.
    for name,info in details.items():
        if info.get("report_copy"):
            mate=("R" if name.startswith("B") else "B")+name[1:]
            # Intact exported bytes are independent of operation/initial
            # save failures and do not establish storage persistence.
            info["report_copy_pair_intact"]=bool(info.get("report_copy_valid") and
                details.get(mate,{}).get("report_copy_valid") and files.get(name)==files.get(mate))
        if info.get("mode")=="compare":
            mate=("R" if name.startswith("B") else "B")+name[1:]
            info["compare_pair_confirmed"]=bool(info.get("compare_consistent") and
                name[0] in "BR" and name not in errors and mate not in errors and
                details.get(mate,{}).get("compare_consistent") and files.get(name)==files.get(mate))
    return dict(files=len(files),pair=target,highest=latest,suite=selected_s,highest_suite=highest_s,
                highest_attempt=latest_attempt,highest_suite_attempt=highest_s_attempt,
                expected_suite=expected_suite,suite_bytes=suite_bytes,suite_crc=suite_crc,suite_selection=suite_selection,
                y_bytes=y_bytes,y_crc=y_crc,y_checks=y_checks,
                t_ok=sum(k[0]=="T" and k.endswith(".TXT") and k not in errors for k in files),
                errors=errors,notes=notes,reports=details,analyzer_revision=ANALYZER_REVISION,
                manifest=manifest(files,read_errors,errors))

def compare_modes(path, default, bypass):
    """Compare two explicitly identified A/Y runs from one immutable read snapshot.

    Each receipt = (S name, S bytes, S CRC, B name, B bytes, B CRC).
    No automatic choice of latest files: missing/overwritten receipts remain visible.
    """
    inputs={}
    for mode,receipt in (("default",default),("bypass",bypass)):
        if len(receipt)!=6:
            raise ValueError("Для каждого режима нужны шесть полей A/Y.")
        sn,sz,sc,bn,bz,bc=(str(x).strip().upper() for x in receipt)
        if not (re.fullmatch(r"S604[0-9]{4}\.TXT",sn) and re.fullmatch(r"B604[0-9]{4}\.TXT",bn)
                and all(re.fullmatch(r"[1-9][0-9]{0,9}",v) and int(v)<=LIMIT for v in (sz,bz))
                and all(re.fullmatch(r"[0-9A-F]{8}",v) for v in (sc,bc))):
            raise ValueError("Режим "+mode+": заполните имена S/B, размеры (1–32768) и CRC32 с экранов.")
        inputs[mode]=(sn,sz,sc,bn,bz,bc)
    if inputs["default"][0]==inputs["bypass"][0] or inputs["default"][3]==inputs["bypass"][3]:
        raise ValueError("Для двух режимов нужны разные имена S и B.")
    snapshot=collect(Path(path))
    files,_=snapshot
    groups,errors,notes={}, {}, []
    for mode,(sn,sz,sc,bn,bz,bc) in inputs.items():
        result=audit(path,bn,sn,sz,sc,bz,bc,_snapshot=snapshot)
        rn="R"+bn[1:]
        names=(sn,bn,rn)
        details=result["reports"]
        relevant=set(names)
        for k in names:
            last=details.get(k,{}).get("SESSION_SD_last","")
            if last:
                end=int(last[4:8])
                relevant.update("T604%04d.TXT"%i for i in range(end-9,end+1))
        relevant.update(k[:-3]+"TMP" for k in list(relevant))
        local={k:v for k,v in result["errors"].items() if k in relevant or k == RECEIPT}
        for k,v in result["errors"].items():
            if k in errors and errors[k]!=v:
                errors[k]+=" / "+v
            else: errors[k]=v
        for k in names:
            info=details.get(k,{})
            if info.get("sd_cache_mode")!=mode:
                local[k]=local.get(k,"")+" / ожидается режим "+mode
            if k==sn and info.get("mode")!="suite_read":
                local[k]=local.get(k,"")+" / нужна серия A без записи"
            if k!=sn and info.get("mode")!="review":
                local[k]=local.get(k,"")+" / нужна повторная сверка Y"
            if "SESSION_SD_ms" not in info:
                local[k]=local.get(k,"")+" / нет корректного времени SD"
        # Full receipt verification of all three copies and source structure is mandatory.
        if result["y_checks"]!={bn:"match",rn:"match"}:
            local[bn]=local.get(bn,"")+" / не подтверждены обе копии с экрана"
        groups[mode]=dict(suite=sn,pair=bn,expected=dict(zip(("s","s_bytes","s_crc","b","b_bytes","b_crc"),inputs[mode])),
                          files={k:details.get(k,{"bytes":len(files[k]),"crc32":crc(files[k])} if files.get(k) is not None else {})
                                 for k in names},t_files=sorted(k for k in relevant if k.startswith("T") and k.endswith(".TXT")),
                          receipt_checks={sn:receipt_status(files,sn,sz,sc),bn:receipt_status(files,bn,bz,bc),
                                          rn:receipt_status(files,rn,bz,bc)},errors=local,passed=not local)
    a,b=groups["default"],groups["bypass"]
    ai,bi=a["files"][a["suite"]],b["files"][b["suite"]]
    same_rom=bool(ai.get("ROM_crc") and ai.get("ROM_file_bytes") and
                  all(ai.get(k)==bi.get(k) for k in ("ROM_crc","ROM_file_bytes")))
    separate_batches=bool(a["t_files"] and b["t_files"] and not (set(a["t_files"]) & set(b["t_files"])))
    if not same_rom: notes.append("Не подтверждён один ROM (размер/CRC32) в обеих сериях.")
    if not separate_batches: notes.append("Нет двух независимых десяток T.")
    # Never infer a speed advantage from a damaged or differently sourced series.
    comparable=a["passed"] and b["passed"] and not errors and same_rom and separate_batches
    return dict(kind="sd_modes",groups=groups,errors=errors,notes=notes,files=len(files),
                same_rom=same_rom,separate_batches=separate_batches,comparable=comparable,
                analyzer_revision=ANALYZER_REVISION,manifest=manifest(files,snapshot[1],errors))

def render_modes(result):
    lines=["B2S 0.6.4 • сравнение кэша DVM",
           "Данные пригодны для сравнения" if result["comparable"] else "Сравнение не подтверждено",
           "Один ROM (размер/CRC32): "+("да" if result["same_rom"] else "нет"),
           "Независимые десятки T: "+("да" if result["separate_batches"] else "нет")]
    labels={"match":"экран совпал","mismatch":"экран отличается","missing":"нет файла","unreadable":"не прочитан"}
    for mode,group in result["groups"].items():
        lines+=["",("Обычный кэш" if mode=="default" else "Без кэша DVM")+" — "+
                ("файлы совпали с экранами" if group["passed"] else "есть замечания")]
        for name,info in group["files"].items():
            lines.append(f"{name}: {info.get('bytes','—')} Б • CRC32 {info.get('crc32','—')} • SD {info.get('SESSION_SD_ms','—')} мс")
            lines.append("  "+labels[group["receipt_checks"][name]])
            if "AUTO_before_report_ms" in info:
                lines.append(f"  До формирования отчёта: {info['AUTO_before_report_ms']} мс")
        lines.extend(k+" — "+v.strip(" /") for k,v in sorted(group["errors"].items()))
    lines+=["","Замечания по всему архиву: "+str(len(result["errors"]))]
    lines.extend(k+" — "+v for k,v in sorted(result["errors"].items()))
    lines+=result["notes"]
    lines+=["", "Время A включает создание и сверку T, время Y — только повторную сверку T.",
            "Это время SD-теста, не скорость записи ROM. Сравнивайте A с A и Y с Y.",
            "Даже две целые серии не доказывают причину сбоя, холодный старт или сохранение в игре."]
    return "\n".join(lines)

def render(result):
    if result.get("kind")=="sd_modes": return render_modes(result)
    lines=["B2S 0.6.4   •   "+("Есть замечания" if result["errors"] else "Проверки файлов пройдены"),
           "Файлов: %d   •   T без ошибок: %d"%(result["files"],result["t_ok"]),
           "Проверяемая пара: "+(result["pair"] or "нет")+"   •   Проверяемая S: "+(result["suite"] or "нет"),
           "Старший номер TXT: "+(result["highest"] or "нет")+" / "+(result["highest_suite"] or "нет"),
           "Видимая попытка TXT/TMP: "+(result["highest_attempt"] or "нет")+" / "+(result["highest_suite_attempt"] or "нет")]
    if result["expected_suite"]:
        lines.append("Экран A — %s   размер %s   CRC32 %s" %
                     (result["expected_suite"],result["suite_bytes"] or "—",result["suite_crc"] or "—"))
    if result["y_checks"]:
        lines.append("Экран Y — %s   %s Б   CRC32 %s" %
                     (result["pair"],result["y_bytes"],result["y_crc"]))
        labels={"match":"размер и CRC32 совпали","mismatch":"расхождение",
                "missing":"нет файла","unreadable":"не прочитан"}
        for key,status in result["y_checks"].items():
            lines.append(key+" — "+labels[status])
    for k in [result["pair"],"R"+result["pair"][1:],result["suite"]]:
        if k in result["reports"]:
            v=result["reports"][k]
            lines.append("%s   %d Б   CRC32 %s"%(k,v["bytes"],v["crc32"]))
            if "sd_cache_mode" in v:
                lines.append("  DVM: "+("без кэша" if v["sd_cache_mode"]=="bypass" else "обычный кэш"))
    for name,info in sorted(result["reports"].items()):
        if info.get("report_copy_valid"):
            first="успех" if info["report_initial"]=="PASS" else "ошибка"
            pair="пара B/R совпала" if info["report_copy_pair_intact"] else "пара B/R не подтверждена"
            lines.append(f"{name} — повторный TXT: {pair}; первичное сохранение: {first}; результат операции: {info.get('report_operation','—')}")
        if info.get("mode")=="manual_write":
            status={"PASS":"завершена","FAIL":"ошибка","CANCELLED":"отменена"}
            outcome=status.get(info.get("manual_result"),"неизвестно") if info.get("manual_consistent") else "противоречивые данные"
            lines.append(f"{name} — CRC тела TXT совпала, ручная запись: {outcome}, ROM: {info.get('manual_rom') or '—'}")
        if info.get("mode")=="quick_write":
            status=info.get("quick_result")
            outcome=("завершена" if info.get("quick_consistent") and name not in result["errors"] else
                     "ошибка или незавершённая запись" if status=="FAIL" else
                     "успех не подтверждён")
            lines.append(f"{name} — CRC тела TXT совпала, автоматическая запись: {outcome}")
        if info.get("mode")=="compare":
            if info.get("compare_consistent"):
                outcome=("совпадение ROM" if info["compare_pair_confirmed"]
                         else "совпадение не подтверждено парой")
            elif info.get("compare_detail")=="different":
                outcome="различий: %d Б, первый адрес %s"%(info["compare_bad_bytes"],info["compare_first_bad"])
            else:
                outcome={"source_close":"ошибка закрытия исходного ROM","source_read":"исходный ROM не прочитан",
                         "incomplete":"не завершена успешно"}.get(info.get("compare_detail"),"успех не подтверждён")
            lines.append(f"{name} — CRC тела TXT совпала, сверка ROM: {outcome}")
        p=info.get("nor_prep")
        if not p or (name.startswith("R") and result["reports"].get("B"+name[1:],{}).get("nor_prep")==p):
            continue
        state={"complete":"завершена","cancelled":"отменена","failed":"ошибка"}[p["status"]]
        lines.append(f"{name} — подготовка NOR ({state}), {p['total_ms']} мс")
        lines.append("Стирание {erase_ms} мс, проверка пустоты {blank_ms} мс, метки {mark_ms} мс, "
                     "сверка {verify_ms} мс, прочее {other_ms} мс".format(**p))
    lines+=[""]+result["notes"]+[k+" — "+v for k,v in sorted(result["errors"].items())]
    lines+=["","Для пропавших файлов нужны имена с экранов A и Y. Без имён выбраны",
            "старшие номера. Сверьте размер и CRC с экраном DS.",
            "Анализ файлов не доказывает холодный старт или сохранение в игре."]
    return "\n".join(lines)

def gui():
    import tkinter as tk
    from tkinter import filedialog,ttk
    from tkinter.scrolledtext import ScrolledText
    root=tk.Tk()
    root.title("Burn2Slot Enhanced • Проверка отчётов 0.6.4 / SD-13")
    root.geometry("800x645")
    multi=tk.BooleanVar(value=False)
    frame=ttk.Frame(root,padding=(14,10,14,0));frame.pack(fill="x")
    def rows(parent):
        entries=[]
        for label in ("A • имя S","Y • имя B"):
            row=ttk.Frame(parent);row.pack(fill="x",pady=3)
            for title,width in ((label,16),("Байты",9),("CRC32",10)):
                ttk.Label(row,text=title).pack(side="left")
                entry=ttk.Entry(row,width=width);entry.pack(side="left",padx=6)
                entries.append(entry)
        return entries
    def values(entries): return [e.get().strip() for e in entries]
    normal=ttk.LabelFrame(frame,text="Обычный режим",padding=6);normal.pack(fill="x")
    primary=rows(normal)
    alternate=ttk.LabelFrame(frame,text="Без кэша DVM",padding=6)
    other=rows(alternate)
    def toggle():
        if multi.get(): alternate.pack(fill="x",pady=4)
        else: alternate.pack_forget()
    ttk.Checkbutton(frame,text="Сравнить два режима по одному ZIP (4 экрана A/Y)",variable=multi,command=toggle).pack(anchor="w",pady=4)
    top=ttk.Frame(root,padding=10);top.pack(fill="x")
    out=ScrolledText(root,wrap="word",padx=14,pady=14,font=("TkDefaultFont",11))
    out.pack(fill="both",expand=True)
    selected=None
    last_result=None
    def show(s):
        out.configure(state="normal");out.delete("1.0","end");out.insert("end",s);out.configure(state="disabled")
    def run():
        nonlocal last_result
        last_result=None
        export.configure(state="disabled")
        if not selected: return
        try:
            v=values(primary)
            result=compare_modes(selected,v,values(other)) if multi.get() else audit(selected,v[3],v[0],v[1],v[2],v[4],v[5])
            last_result=result
            show(render(result))
            export.configure(state="normal")
        except (OSError,ValueError,zipfile.BadZipFile) as e: show("Проверка не выполнена. "+str(e))
    def invalidate(*_):
        nonlocal last_result
        last_result=None
        export.configure(state="disabled")
    def save():
        if last_result is None:return
        path=filedialog.asksaveasfilename(initialfile="B2S_SD_604_summary.json",defaultextension=".json",filetypes=[("JSON","*.json")])
        if path:
            from tkinter import messagebox
            try:
                save_summary(path,last_result)
                messagebox.showinfo("Сводка","JSON сохранён.")
            except (OSError,ValueError) as e: messagebox.showerror("Сводка не сохранена",str(e))
    def choose(zipped):
        nonlocal selected
        path=filedialog.askopenfilename(filetypes=[("ZIP","*.zip")]) if zipped else filedialog.askdirectory()
        if path:
            selected=path
            run()
    ttk.Button(top,text="Выбрать папку",command=lambda:choose(False)).pack(side="right")
    ttk.Button(top,text="Открыть ZIP",command=lambda:choose(True)).pack(side="right",padx=8)
    ttk.Button(top,text="Перепроверить",command=run).pack(side="right",padx=8)
    export=ttk.Button(top,text="Сохранить JSON",command=save,state="disabled")
    export.pack(side="left")
    multi.trace_add("write",invalidate)
    # Trace all entry edits (also paste/programmatic edits), so an old snapshot
    # cannot be exported under changed receipt inputs.
    for e in primary+other:
        variable=tk.StringVar(value=e.get())
        e.configure(textvariable=variable)
        e.receipt_variable=variable
        variable.trace_add("write",invalidate)
    show("Выберите папку или ZIP с отчётами. Для сравнения отметьте флажок и введите четыре экранные строки A/Y: имена S и B, размеры и CRC32. Затем откройте ZIP или нажмите «Перепроверить».\n\nОдиночная проверка по-прежнему доступна с необязательными полями. Программа только читает TXT/TMP. ROM и SAVE не нужны.")
    root.mainloop()

if __name__=="__main__":
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("path",nargs="?");ap.add_argument("--expected");ap.add_argument("--json",action="store_true")
    ap.add_argument("--expected-suite",help="имя S604xxxx.TXT с экрана A")
    ap.add_argument("--suite-bytes",help="размер S в байтах")
    ap.add_argument("--suite-crc",help="CRC32 всего файла S с экрана A")
    ap.add_argument("--y-bytes",help="размер B с экрана Y, вместе с --expected и --y-crc")
    ap.add_argument("--y-crc",help="CRC32 всего B с экрана Y")
    ap.add_argument("--compare-default",nargs=6,metavar=("S","BYTES","CRC","B","BYTES","CRC"))
    ap.add_argument("--compare-bypass",nargs=6,metavar=("S","BYTES","CRC","B","BYTES","CRC"))
    ap.add_argument("--save-summary",help="сохранить JSON в новый файл (без перезаписи)")
    args=ap.parse_args()
    comparing=args.compare_default is not None or args.compare_bypass is not None
    if comparing and (not args.path or not args.compare_default or not args.compare_bypass or
                      any((args.expected,args.expected_suite,args.suite_bytes,args.suite_crc,args.y_bytes,args.y_crc))):
        ap.error("Для сравнения нужны путь, обе группы --compare-* и никакие одиночные параметры.")
    if not args.path and args.save_summary: ap.error("--save-summary требует путь к отчётам.")
    if not args.path: gui()
    else:
        try: result=compare_modes(args.path,args.compare_default,args.compare_bypass) if comparing else audit(args.path,args.expected,args.expected_suite,args.suite_bytes,args.suite_crc,args.y_bytes,args.y_crc)
        except (OSError,ValueError,zipfile.BadZipFile) as e: ap.error(str(e))
        if args.save_summary:
            try: save_summary(args.save_summary,result)
            except (OSError,ValueError) as e: ap.error(str(e))
        print(json.dumps(result,ensure_ascii=False,indent=2) if args.json else render(result))
        sys.exit(int(not result["comparable"] if comparing else bool(result["errors"])))
