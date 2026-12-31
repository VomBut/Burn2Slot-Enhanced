// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone HOST regression for #191; byte fixtures only, no Bus or hardware.
#include "diagnostics.h"
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>

using namespace b2se;

namespace {
unsigned cases = 0, failures = 0;
const std::string profile = "AMD_LINEAR_V1 TEST_8M 8 128 1234 5678 0000 0000";
const std::string other = "AMD_LINEAR_V1 TEST_NEXT 8 128 1235 5679 0000 0000";
const std::string nul(1, '\0');

bool parse(const std::string& bytes, ExternalProfiles& out) {
    FILE* fp = std::tmpfile();
    if (!fp || std::fwrite(bytes.data(), 1, bytes.size(), fp) != bytes.size() ||
        std::fflush(fp) || std::fseek(fp, 0, SEEK_SET)) {
        std::cerr << "fixture I/O failed\n";
        std::exit(2);
    }
    const bool ok = loadProfiles(fp, out);
    if (std::fclose(fp)) {
        std::cerr << "fixture close failed\n";
        std::exit(2);
    }
    return ok;
}

void check(const std::string& name, const std::string& bytes, bool expected,
           size_t count = 0, bool firstProfile = false) {
    // Verify a failure also discards previously populated caller output.
    ExternalProfiles out;
    if (!parse(other, out) || out.size() != 1) std::exit(2);
    const bool ok = parse(bytes, out);
    bool pass = ok == expected && out.size() == count;
    if (pass && firstProfile) {
        pass = out[0].name == "TEST_8M" && out[0].bytes == 8 * MiB &&
               out[0].sectorBytes == 128 * KiB && out[0].id[0] == 0x1234 &&
               out[0].id[1] == 0x5678 && out[0].id[2] == 0 && out[0].id[3] == 0;
    }
    ++cases;
    if (!pass) {
        ++failures;
        std::cerr << "FAIL " << name << ": loaded=" << ok << ", entries=" << out.size() << '\n';
    }
}
}

int main() {
    check("LF", profile + "\n", true, 1, true);
    check("CRLF", profile + "\r\n", true, 1, true);
    check("EOF without LF", profile, true, 1, true);
    check("blank/ASCII comments", "\n\t\r\n# comment\r\n" + profile + " # inline\n# tail", true, 1, true);
    check("two records", profile + "\r\n" + other, true, 2, true);
    check("empty", "", true);
    check("comment only", "# comment", true);
    check("visible extra token", profile + " invalid", false);
    check("duplicate", profile + "\n" + profile, false);
    check("malformed later record", profile + "\ninvalid", false);

    for (const std::string& ending : {std::string(), std::string("\n"), std::string("\r\n")}) {
        const std::string suffix = ending.empty() ? "/EOF" : ending == "\n" ? "/LF" : "/CRLF";
        check("NUL alone" + suffix, nul + ending, false);
        check("NUL after valid record" + suffix, profile + nul + ending, false);
        check("NUL and trailing bytes" + suffix, profile + nul + "junk" + ending, false);
        check("NUL on next line" + suffix, profile + "\n" + nul + "junk" + ending, false);
        check("NUL in terminal comment" + suffix, profile + "\n# tail" + nul + "junk" + ending, false);
        check("NUL in inline comment" + suffix, profile + " # tail" + nul + "junk" + ending, false);
        // All possible insertion points, including inside names/tokens, after
        // a valid prefix, and the beginning of a non-first record.
        for (size_t i = 0; i <= other.size(); ++i) {
            std::string bad = other;
            bad.insert(i, nul);
            check("NUL at second record byte " + std::to_string(i) + suffix,
                  profile + "\n" + bad + ending, false);
        }
    }
    check("NUL on first line followed by valid line", nul + "\n" + profile, false);

    // Existing byte/line/record bounds. A 159-byte buffer includes LF, so
    // 158 non-LF bytes is the maximum accepted line content.
    const std::string maxLine = "#" + std::string(157, 'x');
    check("158 bytes + LF", maxLine + "\n" + profile, true, 1, true);
    check("158 bytes at EOF", profile + "\n" + maxLine, true, 1, true);
    check("159 bytes + LF", profile + "\n" + maxLine + "x\n", false);
    check("159 bytes at EOF", profile + "\n" + maxLine + "x", false);
    std::string comments;
    for (unsigned i = 0; i < 127; ++i) comments += "#\n";
    check("128 lines", comments + profile, true, 1, true);
    check("129 lines", comments + "#\n" + profile, false);
    std::string records;
    for (unsigned i = 0; i < 32; ++i) {
        char row[100];
        std::snprintf(row, sizeof(row), "AMD_LINEAR_V1 TEST_%u 8 128 %04X 5678 0000 0000\n", i, 0x1234 + i);
        records += row;
    }
    check("32 records", records, true, 32);
    check("33 records", records + other, false);

    ExternalProfiles out;
    if (!parse(profile, out)) return 2;
    ++cases;
    if (loadProfiles(nullptr, out) || !out.empty()) {
        ++failures;
        std::cerr << "FAIL null stream must clear output\n";
    }
    std::cout << "#191: " << cases - failures << "/" << cases
              << " PASS, " << failures << " FAIL\n";
    return failures ? 1 : 0;
}
