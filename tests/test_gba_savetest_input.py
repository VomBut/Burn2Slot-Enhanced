# SPDX-License-Identifier: GPL-3.0-or-later
"""#156 HOST only. Default checks the known RED signature and proposed A priority.
--strict checks the unmodified input decision against that contract (currently RED).
"""
from pathlib import Path
import subprocess
import sys
import tempfile

SOURCE = Path(__file__).resolve().parents[1] / "gba_test/source/main.c"

STUB = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define IRQ_VBLANK 1
#define KEY_A 1u
#define KEY_B 2u
static void irqInit(void) {}
static void irqEnable(int irq) {(void)irq;}
static void consoleDemoInit(void) {}
static volatile uint8_t memory[32768];
static const char *frames;
static unsigned previous, down, writes, loads, corrupt;
static void VBlankIntrWait(void) {
    if (!*frames) {
        printf("count=%u writes=%u loads=%u\n", memory[8], writes, loads);
        exit(0);
    }
}
static void scanKeys(void) {
    unsigned held = *frames++ - '0';
    down = held & ~previous;
    previous = held;
}
static unsigned keysDown(void) {return down;}
#define iprintf printf
"""


def once(source, before, after):
    if source.count(before) != 1:
        raise RuntimeError("Review changed SaveTest fixture: " + before)
    return source.replace(before, after)


def compile_host(work, proposal):
    source = SOURCE.read_text(encoding="utf-8")
    source = once(source, "#define SAVE_MEM ((volatile uint8_t*)0x0e000000)",
                  "#define SAVE_MEM memory")
    source = once(source, "static int load(uint32_t* n){",
                  "static int load(uint32_t* n){++loads;")
    source = once(source, "put32(12,~n);",
                  "put32(12,~n); ++writes; if(corrupt) memory[12]^=1;")
    source = once(source, "int main(void){",
                  "int main(int argc,char **argv){frames=argv[1];corrupt=argc>2;")
    if proposal:
        # Only in the temporary comparison build. B remains an independent
        # reread when pressed on a subsequent frame.
        source = once(source, 'if(k&KEY_B)show("Readback");',
                      'else if(k&KEY_B)show("Readback");')
    for name in ("console", "interrupt", "systemcalls", "input"):
        (work / f"gba_{name}.h").write_text("", encoding="ascii")
    (work / "host.c").write_text(STUB + source, encoding="utf-8")
    binary = work / ("proposal" if proposal else "current")
    subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-I", str(work), "host.c", "-o", str(binary)], cwd=work, check=True)
    return binary


OK = "Write + readback: PASS"
FAIL = "WRITE FAILED"
READ = "Readback"
# Frames encode held keys. The initial Ready screen itself calls load once.
CASES = [
    ("000", False, []), ("111", False, [OK]), ("222", False, [READ]),
    ("101", False, [OK, OK]), ("102", False, [OK, READ]),
    ("113", False, [OK, READ]), ("111", True, [FAIL]),
    ("3", False, [OK]), ("333", False, [OK]), ("333", True, [FAIL]),
    ("303", False, [OK, OK]), ("302", True, [FAIL, READ]),
]


def check(binary, strict):
    failures = []
    for frames, corrupt, desired in CASES:
        args = [binary, frames] + (["fault"] if corrupt else [])
        lines = subprocess.check_output(args, text=True, timeout=3).splitlines()
        messages = [line for line in lines if line in ("Ready", OK, FAIL, READ)]
        expected = ["Ready"]
        for msg in desired:
            expected.append(msg)
            if not strict and frames.startswith("3") and msg != READ:
                expected.append(READ)
        writes = sum(msg in (OK, FAIL) for msg in expected)
        loads = len(expected) + 2 * writes
        stats = f"count={writes} writes={writes} loads={loads}"
        if messages != expected or lines[-1] != stats:
            failures.append((frames, corrupt, messages, lines[-1], expected, stats))
    return failures


def main():
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        current = compile_host(work, False)
        differences = check(current, True)
        if sys.argv[1:] == ["--strict"]:
            for case in differences:
                print("RED", case)
            return int(bool(differences))
        if sys.argv[1:]:
            raise SystemExit("usage: test_gba_savetest_input.py [--strict]")
        unexpected = check(current, False)
        if unexpected or len(differences) != 5:
            raise AssertionError((unexpected, differences))
        print("KNOWN RED: 5 A+B cases issue extra Readback, masking PASS or WRITE FAILED")
        errors = check(compile_host(work, True), True)
        if errors:
            raise AssertionError(errors)
        print("HOST proposal only: 12 cases passed, no hardware validation")
        return 0


if __name__ == "__main__":
    sys.exit(main())
