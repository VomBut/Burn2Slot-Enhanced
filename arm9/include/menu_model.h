#pragma once
#include <cstddef>
namespace b2sui {
enum class Action { Analyze, Results, SaveReport, Readback, QuickWrite, ManualWrite, Diagnostics, StartGame,
 Identify, NorAddresses, NorFull, SaveAuto, SaveSram, SaveFlash, SaveEeprom, SdTest, Suite };
struct Item { Action action; const char* ru; const char* en; const char* hintRu; const char* hintEn; };
constexpr Item mainMenu[]={
 {Action::Analyze,"Выбрать и проверить игру","Choose and check game","Только чтение файла с microSD","Read file from microSD only"},
 {Action::Results,"Результаты и картридж","Results and cartridge","Что уже известно о картридже","Show current cartridge status"},
 {Action::SaveReport,"Сохранить отчёт","Save report","Отчёт TXT на microSD","TXT report on microSD"},
 {Action::Readback,"Сверить картридж с файлом","Compare cartridge with file","Только чтение, без стирания","Read only, no erase"},
 {Action::QuickWrite,"Автозапись + проверка","Auto write + verify","Стирает игру и сохранения!","Erases game and saves!"},
 {Action::Suite,"Комплексная проверка","Combined verification","A: чтение / X: с записью","A: read only / X: write"},
 {Action::ManualWrite,"Записать выбранную игру","Write selected game","Нужны проверки картриджа","Cartridge tests required"},
 {Action::Diagnostics,"Диагностика картриджа","Cartridge diagnostics","Определение и опасные тесты","Identify and destructive tests"},
 {Action::StartGame,"Как запустить игру","How to start game","Запуск через меню DS","Start via DS system menu"}
};
constexpr Item diagnosticsMenu[]={
 {Action::SdTest,"Тест microSD","Test microSD (no cart writes)","10 файлов, ROM и SAVE целы","10 files, ROM and SAVE safe"},
 {Action::Identify,"Определить чип (JEDEC/CFI)","Identify chip (JEDEC/CFI)","Только перезаписываемые чипы","Rewritable chips only"},
 {Action::NorAddresses,"NOR: тест адресов [СТИРАЕТ]","NOR: address test [ERASES]","Стирает старую игру!","Erases existing game!"},
 {Action::NorFull,"NOR: полный тест [СТИРАЕТ]","NOR: full test [ERASES]","Долгий тест. Стирает игру!","Long test. Erases game!"},
 {Action::SaveAuto,"SAVE: авто [БЛОК]","SAVE: auto [BLOCKED]","Нет допуска и копии SAVE","No approval or SAVE backup"},
 {Action::SaveSram,"SAVE: SRAM/FRAM [СТИРАЕТ]","SAVE: SRAM/FRAM [ERASES]","Стирает сохранения!","Erases saves!"},
 {Action::SaveFlash,"SAVE: FLASH [БЛОК]","SAVE: FLASH [BLOCKED]","Нет допуска и копии SAVE","No approval or SAVE backup"},
 {Action::SaveEeprom,"SAVE: EEPROM [СТИРАЕТ]","SAVE: EEPROM [ERASES]","Стирает сохранения!","Erases saves!"}
};
constexpr unsigned menuCount(bool advanced){return advanced?sizeof(diagnosticsMenu)/sizeof(Item):sizeof(mainMenu)/sizeof(Item);}
constexpr const Item& menuItem(bool advanced,unsigned cursor){return advanced?diagnosticsMenu[cursor]:mainMenu[cursor];}
constexpr unsigned moveCursor(bool advanced,unsigned cursor,bool up){return (cursor+menuCount(advanced)+(up?menuCount(advanced)-1:1))%menuCount(advanced);}
constexpr bool allowedDuringFault(Action a){return a==Action::Results||a==Action::SaveReport;}
}
