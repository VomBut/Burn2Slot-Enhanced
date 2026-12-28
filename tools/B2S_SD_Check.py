#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline, read-only B2S 0.3.25 report audit. Python 3.9+, standard library."""
import argparse
import json
import re
import sys
import zipfile
import zlib
from pathlib import Path

NAME = re.compile(r"[BRST]325[0-9]{4}\.(?:TXT|TMP)", re.ASCII)
SIZES = (255,511,512,513,1023,1024,2048,2071,4096,8193)
METRICS = "AUTO_before_report_ms AUTO_NOR_ms AUTO_WRITE_ms ERASE_verified_count READBACK_checked_bytes READBACK_bad_bytes ROM_test_passes SAVE_test_passes".split()
LIMIT = 32768
def crc(b):
    return "%08X" % (zlib.crc32(b) & 0xffffffff)

def sample(i):
    prefix = ("B2S SD test T325%04d.TXT\n" % i).encode()
    return prefix + bytes(65+(j+i)%26 for j in range(len(prefix),SIZES[i%10]-11)) + b"REPORT_END\n"

def collect(path):
    # Single directory only. Never extract archive paths or follow links.
    files, folders, faults = {}, set(), {}
    total = 0
    def add(name, size, opener):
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
        total += size
        if len(files)>4000 or total>32*1024*1024:
            raise ValueError("Лимит — 4000 файлов и 32 МиБ отчётов.")
        if size>LIMIT:
            faults[key]="размер более 32 КиБ"
            return
        try:
            with opener() as f:
                b=f.read(LIMIT+1)
            if len(b)!=size:
                raise ValueError("длина файла изменилась")
            files[key]=b
        except (OSError, RuntimeError, EOFError, zipfile.BadZipFile, zlib.error, ValueError):
            faults[key]="не удалось прочитать файл или проверить ZIP"
    if path.is_dir():
        for p in path.iterdir():
            if p.is_file() and not p.is_symlink():
                add(p.name,p.stat().st_size,lambda: p.open("rb"))
    else:
        with zipfile.ZipFile(path) as z:
            for item in z.infolist():
                if not item.is_dir():
                    add(item.filename,item.file_size,lambda: z.open(item))
    if not files:
        raise ValueError("Не найдены B325, R325, S325 или T325. Выберите папку с TXT версии 0.3.25 или ZIP.")
    return files,faults

def parse(b):
    if not b.startswith(b"Burn2Slot Enhanced v0.3.25 EXPERIMENTAL\n"):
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

def audit(path, expected=None):
    files,errors=collect(Path(path))
    if expected:
        expected=expected.upper()
        if not re.fullmatch(r"B325[0-9]{4}\.TXT",expected):
            raise ValueError("Укажите имя B325xxxx.TXT с экрана Y.")
    reports,notes,details={},[],{}
    def issue(k,msg):
        errors[k]=errors[k]+" / "+msg if k in errors else msg
    def num(k):
        return int(k[4:8])
    pairs=set()
    suites=[]
    batches=set()
    for k,b in sorted(files.items()):
        if k.endswith(".TMP"):
            issue(k,"остался временный файл")
            continue
        if k[0] in "BR": pairs.add(num(k))
        if k[0]=="S": suites.append(k)
        if k[0]=="T": batches.add(num(k)//10)
        if b is None: continue
        if not b:
            issue(k,"пустой файл")
            continue
        if k[0]=="T":
            if b!=sample(num(k)): issue(k,"содержимое T не совпадает с эталоном")
            continue
        details[k]={"bytes":len(b),"crc32":crc(b)}
        try:
            d=parse(b)
        except ValueError as e:
            issue(k,str(e))
            continue
        reports[k]=d
        mode=d["SESSION_mode"]
        details[k]["mode"]=mode[:32]
        if k[0]=="S" and mode not in ("suite_read","suite_write"):
            issue(k,"неверный режим серии")
        if d.get("SESSION_checks")=="FAIL":
            issue(k,"в отчёте зафиксирован сбой проверки")
        if d.get("SESSION_REPORT")=="FAIL":
            issue(k,"первичное сохранение отчёта завершилось ошибкой")
        if mode not in ("suite_read","suite_write","review","compare","quick_write"):
            notes.append(k+" — проверена только целостность TXT")
            continue
        # RUNNING is expected: the receipt is produced after this snapshot.
        checks=dict(SESSION_checks="PASS",SESSION_FILE_READ="PASS",SESSION_READBACK="PASS",
                    READBACK_attempted="1",READBACK_passed="1",READBACK_complete="1",
                    READBACK_first_bad="FFFFFFFF",READBACK_bad_bytes="0")
        size=d.get("ROM_file_bytes","")
        rom=d.get("ROM_crc","")
        if not re.fullmatch("[0-9]{1,10}",size) or not 192<=int(size)<=33554432 or not re.fullmatch("[0-9A-F]{8}",rom):
            issue(k,"неверная длина или CRC ROM")
        for part in ("expected","checked"): checks["READBACK_"+part+"_bytes"]=size
        for part in ("expected","file","cart"): checks["READBACK_"+part+"_crc"]=rom
        for stage in "DETECT FILE_CHECK SAVE NOR WRITE VERIFY INIT".split():
            checks["SESSION_"+stage]="PASS" if mode.endswith("_write") else "SKIP"
        if mode in ("suite_read","suite_write","review"):
            review=mode=="review"
            checks.update(SESSION_SD_attempted="1",SESSION_SD_passed="1",SESSION_SD_error="0",
                          SESSION_SD_created="0" if review else "10",SESSION_SD_rechecked="10",
                          SESSION_SD_stage="previous batch verified" if review else "verified")
            last=d.get("SESSION_SD_last","")
            if re.fullmatch(r"T325[0-9]{3}9\.TXT",last):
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
    for batch in sorted(batches):
        for i in range(batch*10,batch*10+10):
            key="T325%04d.TXT"%i
            if key not in files: issue(key,"нет файла T")
    for k,d in reports.items():
        if d["SESSION_mode"]!="review": continue
        ref=d.get("PREVIOUS_report","")
        if not re.fullmatch(r"S325[0-9]{4}\.TXT",ref) or ref not in reports:
            issue(k,"связанный отчёт S отсутствует или повреждён")
            continue
        s=reports[ref]
        if ref in errors or s.get("SESSION_SD_last")!=d.get("SESSION_SD_last") or any(
            d.get(a)!=s.get(b) for a,b in [("ROM_crc","ROM_crc"),("ROM_file_bytes","ROM_file_bytes"),
            ("PREVIOUS_mode","SESSION_mode")]+[("PREVIOUS_"+x,x) for x in METRICS]):
            issue(k,"данные Y не согласуются с "+ref)
    if expected: pairs.add(num(expected))
    for i in sorted(pairs):
        b,r=("B325%04d.TXT"%i,"R325%04d.TXT"%i)
        for k in (b,r):
            if k not in files: issue(k,"файл пары отсутствует")
        if b in reports and r in reports and files[b]!=files[r]:
            issue(b,"пара различается с "+r)
            issue(r,"пара различается с "+b)
        for k,other in ((b,r),(r,b)):
            if k in errors and other in reports and other not in errors:
                notes.append(other+" — целая копия для "+k+". Сохраните её отдельно.")
    latest="B325%04d.TXT"%max(pairs) if pairs else ""
    target=expected or latest
    if not suites: issue("S325","нет отчёта серии A")
    if not target: issue("B325/R325","нет пары после Y")
    else:
        if expected and expected!=latest: notes.append("Выбран номер с экрана, старший номер отличается.")
        d=reports.get(target) or reports.get("R"+target[1:])
        if d and d["SESSION_mode"]!="review":
            issue(target,"пара не подтверждает повторную сверку Y")
        elif d and suites and d.get("PREVIOUS_report")!=max(suites):
            issue(target,"Y ссылается на другую серию, старшая S — "+max(suites))
    return dict(files=len(files),pair=target,highest=latest,suite=max(suites,default=""),
                t_ok=sum(k[0]=="T" and k.endswith(".TXT") and k not in errors for k in files),
                errors=errors,notes=notes,reports=details)

def render(result):
    lines=["B2S 0.3.25   •   "+("Есть замечания" if result["errors"] else "Проверки файлов пройдены"),
           "Файлов: %d   •   T без ошибок: %d"%(result["files"],result["t_ok"]),
           "Проверяемая пара: "+(result["pair"] or "нет")+"   •   Старшая S: "+(result["suite"] or "нет")]
    for k in [result["pair"],"R"+result["pair"][1:],result["suite"]]:
        if k in result["reports"]:
            v=result["reports"][k]
            lines.append("%s   %d Б   CRC32 %s"%(k,v["bytes"],v["crc32"]))
    lines+=[""]+result["notes"]+[k+" — "+v for k,v in sorted(result["errors"].items())]
    lines+=["","Без имени с экрана выбран наибольший номер B/R. Пропавшую целиком пару",
            "без номера обнаружить нельзя. Сверьте размер и CRC с экраном DS.",
            "Анализ файлов не доказывает холодный старт или сохранение в игре."]
    return "\n".join(lines)

def gui():
    import tkinter as tk
    from tkinter import filedialog,ttk
    from tkinter.scrolledtext import ScrolledText
    root=tk.Tk()
    root.title("Burn2Slot Enhanced • Проверка отчётов 0.3.25")
    root.geometry("780x525")
    top=ttk.Frame(root,padding=14);top.pack(fill="x")
    ttk.Label(top,text="Имя с экрана Y (необязательно)").pack(side="left")
    name=ttk.Entry(top,width=18);name.pack(side="left",padx=8)
    out=ScrolledText(root,wrap="word",padx=14,pady=14,font=("TkDefaultFont",11))
    out.pack(fill="both",expand=True)
    def show(s):
        out.configure(state="normal");out.delete("1.0","end");out.insert("end",s);out.configure(state="disabled")
    def choose(zipped):
        path=filedialog.askopenfilename(filetypes=[("ZIP","*.zip")]) if zipped else filedialog.askdirectory()
        if path:
            try: show(render(audit(path,name.get().strip())))
            except (OSError,ValueError,zipfile.BadZipFile) as e: show("Проверка не выполнена. "+str(e))
    ttk.Button(top,text="Выбрать папку",command=lambda:choose(False)).pack(side="right")
    ttk.Button(top,text="Открыть ZIP",command=lambda:choose(True)).pack(side="right",padx=8)
    show("Выберите папку с TXT или ZIP с одной папкой отчётов.\n\nЕсли записали имя B325xxxx.TXT с экрана Y, введите его перед выбором.\n\nПрограмма только читает файлы. ROM и SAVE не нужны.")
    root.mainloop()

if __name__=="__main__":
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("path",nargs="?");ap.add_argument("--expected");ap.add_argument("--json",action="store_true")
    args=ap.parse_args()
    if not args.path: gui()
    else:
        try: result=audit(args.path,args.expected)
        except (OSError,ValueError,zipfile.BadZipFile) as e: ap.error(str(e))
        print(json.dumps(result,ensure_ascii=False,indent=2) if args.json else render(result))
        sys.exit(int(bool(result["errors"])))
