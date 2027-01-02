# SPDX-License-Identifier: GPL-3.0-or-later
"""#217: run the actual SaveTest C event loop on synthetic HOST memory.

Derived from the #156 / PR #168 reproducer by the same contributor.
No GBA execution, physical SRAM, persistence, IRQ or DMA simulation.
The only source substitutions redirect SAVE_MEM to a local array, count
load/write events, inject a synthetic readback fault and exit the test loop.
The actual event decision and record codec are not replaced.
"""
from pathlib import Path
import subprocess
import tempfile
import unittest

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
static void init_memory(const char *seed) {
    for (unsigned i=0; i<sizeof(memory); ++i) memory[i]=(uint8_t)(i*29u+17u);
    if (strcmp(seed, "invalid") != 0) {
        const char tag[]="B2SETEST";
        uint32_t n=(uint32_t)strtoul(seed,NULL,16);
        for (unsigned i=0;i<8;++i) memory[i]=(uint8_t)tag[i];
        for (unsigned i=0;i<4;++i) {
            memory[8+i]=(uint8_t)(n>>(8*i));
            memory[12+i]=(uint8_t)((~n)>>(8*i));
        }
    }
}
static void VBlankIntrWait(void) {
    if (!*frames) {
        unsigned tail_ok=1;
        for (unsigned i=16; i<sizeof(memory); ++i)
            if(memory[i]!=(uint8_t)(i*29u+17u)) tail_ok=0;
        printf("writes=%u loads=%u tail=%u record=",writes,loads,tail_ok);
        for (unsigned i=0;i<16;++i) printf("%02x",(unsigned)memory[i]);
        puts(""); exit(0);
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
        raise RuntimeError("SaveTest fixture changed: " + before)
    return source.replace(before, after, 1)


def compile_host(work, opt):
    source = SOURCE.read_text(encoding="utf-8")
    source = once(source, "#define SAVE_MEM ((volatile uint8_t*)0x0e000000)",
                  "#define SAVE_MEM memory")
    source = once(source, "static int load(uint32_t* n){",
                  "static int load(uint32_t* n){++loads;")
    source = once(source, "put32(12,~n);",
                  "put32(12,~n); ++writes; if(corrupt) memory[12]^=1;")
    source = once(source, "int main(void){",
                  "int main(int argc,char **argv){"
                  "if(argc!=4)return 2; frames=argv[1];"
                  "corrupt=argv[2][0]=='1'; init_memory(argv[3]);")
    for name in ("console", "interrupt", "systemcalls", "input"):
        (work / f"gba_{name}.h").write_text("", encoding="ascii")
    (work / "host.c").write_text(STUB + source, encoding="utf-8")
    binary = work / ("host" + opt[1:])
    subprocess.run(["cc", "-std=c11", opt, "-Wall", "-Wextra", "-Werror",
                    "-I", str(work), "host.c", "-o", str(binary)],
                   cwd=work, check=True)
    return binary


OK = "Write + readback: PASS"
FAIL = "WRITE FAILED"
READ = "Readback"
# First twelve scenarios retain the exact #168 input and message oracle.
CASES = [
    ("000", False, [], None), ("111", False, [OK], 1),
    ("222", False, [READ], None), ("101", False, [OK, OK], 2),
    ("102", False, [OK, READ], 1), ("113", False, [OK, READ], 1),
    ("111", True, [FAIL], 1), ("3", False, [OK], 1),
    ("333", False, [OK], 1), ("333", True, [FAIL], 1),
    ("303", False, [OK, OK], 2), ("302", True, [FAIL, READ], 1),
    # Newly pressed A with B held; newly pressed B with A held; swapping,
    # separate reread after failure, then a fresh explicit failed attempt.
    ("233", False, [READ, OK], 1), ("132", False, [OK, READ], 1),
    ("3102", False, [OK, READ], 1), ("2303", True, [READ, FAIL, FAIL], 1),
    ("03010302", False, [OK, OK, OK, READ], 3),
]
SEEDED = [
    ("222", False, "123456fe", [READ], 0x123456FE),
    ("333", False, "123456fe", [OK], 0x123456FF),
    ("303", False, "ffffffff", [OK, OK], 1),
    ("3", False, "ffffffff", [OK], 0),
    ("3", True, "123456fe", [FAIL], 0x123456FF),
    ("302", True, "ffffffff", [FAIL, READ], 0),
]


def record(n, corrupt=False):
    if n is None:
        return bytes((i*29+17) & 255 for i in range(16)).hex()
    return (b"B2SETEST" + n.to_bytes(4, "little") +
            ((~n & 0xffffffff) ^ int(corrupt)).to_bytes(4, "little")).hex()


class Priority(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.binaries = [compile_host(Path(cls.tmp.name), opt) for opt in ("-O0", "-O2")]

    def exercise(self, frames, corrupt, expected, counter, seed="invalid"):
        expected = ["Ready", *expected]
        writes = sum(msg in (OK, FAIL) for msg in expected)
        loads = len(expected) + 2*writes
        stats = (f"writes={writes} loads={loads} tail=1 record="
                 + record(counter, corrupt and writes > 0))
        for binary in self.binaries:
            with self.subTest(frames=frames, corrupt=corrupt, seed=seed,
                              binary=binary.name):
                lines = subprocess.check_output(
                    [binary, frames, str(int(corrupt)), seed],
                    text=True, timeout=3).splitlines()
                messages = [line for line in lines if line in ("Ready", OK, FAIL, READ)]
                self.assertEqual(messages, expected)
                self.assertEqual(lines[-1], stats)

    def test_reference_and_transitions(self):
        for frames, corrupt, expected, counter in CASES:
            self.exercise(frames, corrupt, expected, counter)

    def test_full_counter_and_tail(self):
        for frames, corrupt, seed, expected, counter in SEEDED:
            self.exercise(frames, corrupt, expected, counter, seed)


if __name__ == "__main__":
    unittest.main(verbosity=2)
