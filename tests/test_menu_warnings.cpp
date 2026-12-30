// SPDX-License-Identifier: GPL-3.0-or-later
#include "menu_model.h"
#include <cstdio>
#include <cstring>

namespace {
using b2sui::Action;
using b2sui::Item;

// Reviewed bilingual wording, keyed by operation rather than cursor position.
// Exact comparisons are intentional: merely finding "erase" would also accept
// "does not erase", and merely finding A and X would accept reversed controls.
// Any deliberate rewording of these safety messages needs semantic review.
struct Contract {
    Action action;
    bool advanced;
    const char* name;
    const char* ru;
    const char* en;
    const char* hintRu;
    const char* hintEn;
};

constexpr Contract contracts[] = {
    {Action::NorAddresses, true, "NOR addresses",
     "NOR: тест адресов [СТИРАЕТ]", "NOR: address test [ERASES]",
     "Стирает старую игру!", "Erases existing game!"},
    {Action::NorFull, true, "NOR full",
     "NOR: полный тест [СТИРАЕТ]", "NOR: full test [ERASES]",
     "Долгий тест. Стирает игру!", "Long test. Erases game!"},
    {Action::SaveAuto, true, "SAVE auto",
     "SAVE: авто [СТИРАЕТ]", "SAVE: auto [ERASES]",
     "Стирает сохранения!", "Erases saves!"},
    {Action::SaveSram, true, "SAVE SRAM/FRAM",
     "SAVE: SRAM/FRAM [СТИРАЕТ]", "SAVE: SRAM/FRAM [ERASES]",
     "Стирает сохранения!", "Erases saves!"},
    {Action::SaveFlash, true, "SAVE FLASH",
     "SAVE: FLASH [СТИРАЕТ]", "SAVE: FLASH [ERASES]",
     "Стирает сохранения!", "Erases saves!"},
    {Action::SaveEeprom, true, "SAVE EEPROM",
     "SAVE: EEPROM [СТИРАЕТ]", "SAVE: EEPROM [ERASES]",
     "Стирает сохранения!", "Erases saves!"},
    {Action::QuickWrite, false, "QuickWrite (both game and saves)",
     "Автозапись + проверка", "Auto write + verify",
     "Стирает игру и сохранения!", "Erases game and saves!"},
    {Action::Suite, false, "Suite (A read / X write)",
     "Комплексная проверка", "Combined verification",
     "A: чтение / X: с записью", "A: read only / X: write"},
    {Action::Readback, false, "Readback (no erase)",
     "Сверить картридж с файлом", "Compare cartridge with file",
     "Только чтение, без стирания", "Read only, no erase"},
};

const Item* findAction(const Contract& c) {
    for (unsigned i = 0; i < b2sui::menuCount(c.advanced); ++i) {
        const auto& item = b2sui::menuItem(c.advanced, i);
        if (item.action == c.action) return &item;
    }
    return nullptr;
}

unsigned checks = 0, failures = 0;

void checkText(const Contract& c, const char* field,
               const char* actual, const char* expected) {
    ++checks;
    if (!actual || std::strcmp(actual, expected) != 0) {
        ++failures;
        std::fprintf(stderr, "RED %s / %s: expected [%s], got [%s]\n",
                     c.name, field, expected, actual ? actual : "(missing)");
    }
}
} // namespace

int main() {
    for (const auto& c : contracts) {
        const Item* item = findAction(c);
        checkText(c, "RU label", item ? item->ru : nullptr, c.ru);
        checkText(c, "EN label", item ? item->en : nullptr, c.en);
        checkText(c, "RU warning", item ? item->hintRu : nullptr, c.hintRu);
        checkText(c, "EN warning", item ? item->hintEn : nullptr, c.hintEn);
    }
    std::printf("%s menu warning semantics: %u/%u passed (%u failed)\n",
                failures ? "RED" : "PASS", checks - failures, checks, failures);
    return failures ? 1 : 0;
}
