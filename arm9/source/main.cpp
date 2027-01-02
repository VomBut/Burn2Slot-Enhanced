// SPDX-License-Identifier: GPL-3.0-or-later
#include <nds.h>
#include <fat.h>
#ifndef B2SE_TEST_HOST
#include <calico/system/tick.h>
#endif
#include <stdio.h>
#include <string>
#include <unistd.h>
#include <sys/stat.h>
#include <cerrno>
#include "diagnostics.h"
#include "flasher.h"
#include "file_browse.h"
#include "util.h"
#include "menu_model.h"
#include "readback.h"
#include "report_io.h"
#include "write_alert.h"
#define iprintf printBottom
using namespace b2se;
static bool clockOk=false;
static bool sdCacheBypass=false;
// Both shoulder buttons are sampled before mount. No fallback or remount.
static bool initSd(unsigned held){
    sdCacheBypass=(held&(KEY_L|KEY_R))==(KEY_L|KEY_R);
    return sdCacheBypass?fatInit(0,true):fatInitDefault();
}
static uint32_t clockSampleMs=0;
#ifndef B2SE_TEST_HOST
static void startClock(){
    // Pinned Calico tickGetCount() reads Timer 2 but does not initialize it.
    tickInit();
    auto before=tickGetCount();
    for(unsigned i=0;i<4;++i)swiWaitForVBlank();
    clockSampleMs=uint32_t((tickGetCount()-before)*1000/TICK_FREQ);
    clockOk=clockSampleOk(clockSampleMs);
}
class DsBus final:public Bus {
public:
    uint32_t clockMs()override{return uint32_t(tickGetCount()*1000/TICK_FREQ);}
    uint16_t readRom(uint32_t w)override{return w<MaxRom/2?reinterpret_cast<volatile uint16_t*>(0x08000000)[w]:0xffff;}
    bool matchesRom(uint32_t start,uint32_t words,const uint8_t* expected)override{
        // One bounds check per span, still one volatile Slot-2 halfword per word.
        const volatile uint16_t* slot=reinterpret_cast<const volatile uint16_t*>(0x08000000);
        return compareRomWords(start,words,expected,[slot](uint32_t w){return slot[w];});
    }
    bool matchesMarkers(uint32_t start,uint32_t words,const uint16_t* expected,MarkerFailure& failure)override{
        const volatile uint16_t* slot=reinterpret_cast<const volatile uint16_t*>(0x08000000);
        return compareMarkerWords(start,words,expected,failure,[slot](uint32_t w){return slot[w];});
    }
    void writeRom(uint32_t w,uint16_t v)override{if(w<MaxRom/2){reinterpret_cast<volatile uint16_t*>(0x08000000)[w]=v;for(unsigned i=0;i<15;++i)asm volatile("nop");}}
    // EEPROM transport at the Slot-2 high address; DMA with fixed cart endpoint.
    // Hardware validation pending; selected known EEPROM only.
    bool eepromWriteBits(const uint16_t* data,size_t count)override{
        if(!clockOk||!count||count>81||dmaBusy(3))return false;
        alignas(32) static uint16_t tx[96];for(size_t i=0;i<count;++i)tx[i]=data[i]&1;
        DC_FlushRange(tx,sizeof(tx));
        unsigned old=gbacartSetTiming(GBA_WAIT_ROM_MASK,GBA_WAIT_ROM_N_18|GBA_WAIT_ROM_S_6);
        DMA_SRC(3)=(uint32_t)tx;DMA_DEST(3)=0x09ffff00;DMA_CR(3)=DMA_ENABLE|DMA_16_BIT|DMA_DST_FIX|count;
        dmaBusyWait(3);gbacartSetTiming(GBA_WAIT_ROM_MASK,old);return true;
    }
    bool eepromReadBits(uint16_t* data,size_t count)override{
        if(!count||count>68||dmaBusy(3))return false;
        alignas(32) static uint16_t rx[96];DC_InvalidateRange(rx,sizeof(rx));
        unsigned old=gbacartSetTiming(GBA_WAIT_ROM_MASK,GBA_WAIT_ROM_N_18|GBA_WAIT_ROM_S_6);
        DMA_SRC(3)=0x09ffff00;DMA_DEST(3)=(uint32_t)rx;DMA_CR(3)=DMA_ENABLE|DMA_16_BIT|DMA_SRC_FIX|count;
        dmaBusyWait(3);gbacartSetTiming(GBA_WAIT_ROM_MASK,old);DC_InvalidateRange(rx,sizeof(rx));
        for(size_t i=0;i<count;++i)data[i]=rx[i]&1;
        return true;
    }
    bool eepromReady()override{
        if(!clockOk)return false;
        uint64_t start=tickGetCount();unsigned old=gbacartSetTiming(GBA_WAIT_ROM_MASK,GBA_WAIT_ROM_N_18|GBA_WAIT_ROM_S_6);
        bool ok=false;unsigned budget=0x100000;while(budget--&&tickGetCount()-start<ticksFromUsec(30000)){if(readRom((MaxRom-256)/2)&1){ok=true;break;}}
        gbacartSetTiming(GBA_WAIT_ROM_MASK,old);return ok;
    }
    uint8_t readSave(uint32_t a)override{return a<SaveWindow?reinterpret_cast<volatile uint8_t*>(0x0a000000)[a]:0xff;}
    void writeSave(uint32_t a,uint8_t v)override{if(a<SaveWindow)reinterpret_cast<volatile uint8_t*>(0x0a000000)[a]=v;}
};
static DsBus bus;
#endif
static Cart cart;static RomInfo selected;static std::string filename,base,lastReport;
static bool hasRom=false,fault=false,sdReady=false;
static Receipt receipt;
static WriteStop writeStop;
static bool writing=false;
static void pollControls(){
    scanKeys();
    const unsigned key=keysDown();
    if(key&KEY_SELECT)toggleScreens();
    if(writing&&(key&KEY_B)&&!writeStop.requested){
        writeStop.requested=true;
        iprintf("\x1b[13;0H                                ");
        iprintf("\x1b[15;0H                                \x1b[15;0H%s",tr("Остановка...","Stopping..."));
    }
}
static void beginWrite(){
    writeStop={};writeStop.poll=pollControls;writing=true;
    iprintf("\x1b[15;0H%s",tr("B: остановить без отката","B: stop (no rollback)"));
}
static void finishWrite(){
    writing=false;
    if(writeStop.stopped){
        cart.programmed=false;cart.romTest.passed=false;
        if(!cart.session.saveInit.failed())cart.operation="cancelled by B; ROM/SAVE may be incomplete";
    }
}
// Close exactly once. A failure may be returned without a useful errno.
static bool closeSource(FILE* f){
    cart.session.sourceCloseAttempted=true;
    errno=0;
    const int rc=fclose(f),e=errno;
    cart.session.sourceCloseError=rc==0?0:e>0?e:EIO;
    return rc==0;
}
static bool sourceClosedOk(){
    return cart.session.sourceCloseAttempted&&!cart.session.sourceCloseError;
}
static void notifyWrite(bool ok,bool saved){
    playAlert(!saved||cart.session.sourceCloseError||cart.session.saveInit.failed()||!strcmp(cart.session.manualResult,"FAIL")?Alert::Error:writeStop.stopped?Alert::Cancelled:ok?Alert::Done:Alert::Error);
}
static bool closeRequested=false;
static uint32_t reportMs=0;
static const char* reportStage="not saved";static int reportError=0;
static ExternalProfiles extraProfiles;static const char* profileFileState="absent";
static std::string path(const char* name){return base+(base.empty()||base.back()=='/'?"":"/")+name;}
static unsigned getKey(){
    while(pmMainLoop()){swiWaitForVBlank();scanKeys();unsigned k=keysDown();
        if(k&KEY_SELECT){toggleScreens();return KEY_SELECT;}if(k)return k;}
    return KEY_B;
}
static void waitKey(){iprintf(tr("\nA/B: назад   SELECT: экран\n","\nA/B: back   SELECT: screen\n"));for(;;){unsigned k=getKey();if(k&(KEY_A|KEY_B))return;}}
static bool confirm(const char* msg){
    iprintf(tr("\x1b[2J%s\n\nA: подтвердить  B: отмена\n","\x1b[2J%s\n\nA: confirm  B: cancel\n"),msg);
    for(;;){unsigned k=getKey();if(k&KEY_B)return false;if(k&KEY_A)return true;}
}
static const char* fitRu(Fit f){switch(f){
    case Fit::Invalid:return tr("Неверный ROM","Invalid ROM");case Fit::TooLarge:return tr("ROM слишком большой","ROM too large");
    case Fit::SaveTooSmall:return tr("Мало SAVE","SAVE too small");case Fit::NeedsPatch:return tr("Нужен патч SAVE","SAVE patch needed");
    case Fit::Compatible:return tr("ROM/SAVE подходят","ROM/SAVE compatible");default:return tr("Не подтверждено","Not confirmed");}}
static const char* sdCacheLabel(){
    return sdCacheBypass?tr("SD: без кэша DVM","SD: DVM cache off"):tr("SD: обычный кэш DVM","SD: default DVM cache");
}
static void topStatus(){
    printTop(tr("\x1b[2JBurn2Slot Enhanced v0.6.9\nЭкспериментальная сборка\n\n","\x1b[2JBurn2Slot Enhanced v0.6.9\nExperimental build\n\n"));
    printTop(tr("JEDEC %04X:%04X\nCFI: %lu КБ\nROM: %lu КБ%s\n","JEDEC %04X:%04X\nCFI: %lu KiB\nROM: %lu KiB%s\n"),cart.maker,cart.device,(unsigned long)(cart.cfi.bytes/KiB),(unsigned long)(cart.romLimit/KiB),cart.capacityUncertain?" ?":"");
    printTop(tr("SAVE: %s\nРазмер: %lu КБ\n","SAVE: %s\nSize: %lu KiB\n"),saveName(cart.save.type),(unsigned long)(cart.save.bytes/KiB));
    printTop(tr("ROM тест: %s\nSAVE тест: %s\n","ROM test: %s\nSAVE test: %s\n"),cart.romTest.passed?"OK":cart.romTest.attempted?"FAIL":"?",cart.saveTest.passed?"OK":cart.saveTest.attempted?"FAIL":"?");
    printTop(tr("Профили SD: %u (%s)\n","Profiles SD: %u (%s)\n"),unsigned(extraProfiles.size()),profileFileState);
    printTop(tr("Смен экрана: %u\n","UI switches: %u\n"),screenSwitchCount());
    if(hasRom)printTop("\n%.12s\n%s\n",selected.title,fitRu(compatibility(cart,selected)));
    if(!clockOk)printTop(tr("\nСТОП: ошибка таймера\n","\nSTOP: clock failure\n"));
    if(fault)printTop(tr("\nСТОП: ошибка шины\n","\nSTOP: bus error\n"));
}
// The original TXT attempt is immutable for the session. A later B/R
// export has its own receipt; its success must not hide the original failure.
static void showInitialReport(unsigned row){
    if(!strcmp(cart.session.initialReport,"NOT_RUN"))return;
    const bool ok=!strcmp(cart.session.initialReport,"PASS");
    iprintf("\x1b[%u;0H%s",row,ok?tr("Первый TXT: OK","First TXT: PASS"):
                                     tr("Первый TXT: СБОЙ","First TXT: FAIL"));
}
static void details(){
    topStatus();
    iprintf(tr("\x1b[2JДиагностика\n","\x1b[2JDiagnostic results\n"));
    iprintf("JEDEC %04X:%04X\nCFI %luK | ROM %luK%s\n",cart.maker,cart.device,(unsigned long)(cart.cfi.bytes/KiB),(unsigned long)(cart.romLimit/KiB),cart.capacityUncertain?"?":"");
    iprintf("ROM %s | %lu pass\nSAVE %s | %lu pass\n",cart.romTest.passed?"OK":cart.romTest.attempted?"FAIL":"?",(unsigned long)cart.romTest.passes,cart.saveTest.passed?"OK":cart.saveTest.attempted?"FAIL":"?",(unsigned long)cart.saveTest.passes);
    iprintf("SAVE %s %luK\n",saveName(cart.save.type),(unsigned long)(cart.save.bytes/KiB));
    iprintf("ROM err %lu | SAVE err %lu\n",(unsigned long)cart.romTest.badBytes,(unsigned long)cart.saveTest.badBytes);
    iprintf(tr("Запись ROM: %s\n","ROM written: %s\n"),cart.programmed?"OK":"--");
    if(hasRom)iprintf("%.12s | %luK\nCRC %08lX\n",selected.title,(unsigned long)(selected.bytes/KiB),(unsigned long)selected.crc);
    if(cart.readback.attempted){
        const auto& rb=cart.readback;
        iprintf(tr("Сверка: %s\n","Compare: %s\n"),rb.passed?tr("совпало","match"):!rb.complete?tr("не завершена","incomplete"):rb.fileCrc!=rb.expectedCrc?tr("файл изменён","source changed"):tr("не совпало","mismatch"));
        iprintf(tr("Отличий: %lu байт\n","Differences: %lu bytes\n"),(unsigned long)rb.badBytes);
    }
    iprintf(tr("Подробности: кнопка X\n","Details: press X\n"));
    iprintf(tr("Отчёт: %s\n","Report: %s\n"),lastReport.empty()?"--":lastReport.c_str());
    if(reportError)iprintf("SD: %.20s (%d)\n",reportStage,reportError);
    else if(!lastReport.empty())iprintf("%lu B  CRC %08lX\n",(unsigned long)receipt.bytes,(unsigned long)receipt.crc);
    if(cart.session.sourceCloseError)
        iprintf("\x1b[15;0H%s (%d)",tr("Ошибка закрытия ROM","ROM close error"),cart.session.sourceCloseError);
    else if(cart.session.saveInit.failed())
        iprintf("\x1b[15;0H%s",tr("Ошибка очистки SAVE","SAVE init error"));
    else if(fault&&writeStop.norChanged)
        iprintf("\x1b[15;0H%s",tr("NOR не совпала. Перезапуск DS","NOR mismatch. Restart DS"));
    else if(!strcmp(cart.session.manualResult,"FAIL"))
        iprintf("\x1b[15;0H%s",tr("Ошибка записи ROM","ROM programming error"));
    else if(cart.operation.find("cancelled by B")==0)
        iprintf("\x1b[15;0H%s",tr("Отмена! Проверьте ROM и SAVE","Stopped! Check ROM and SAVE"));
    iprintf("\x1b[16;0H%s",tr("X: полный отчёт на экране","X: full report on screen"));
    iprintf("\x1b[17;0H%s",tr("A/B: назад  SELECT: экран","A/B: back  SELECT: screen"));
    showInitialReport(18);
}
// Read-only reports must not inherit previous active tests, write traces
// or an apparent programming authorization. Keep live cart eligibility intact.
static std::string currentReport(const char* copyInitial=nullptr){
    cart.sdCacheBypass=sdCacheBypass;
    if(cart.session.readOnly){
        Cart snapshot;
        snapshot.restored=cart.restored;snapshot.headerOk=cart.headerOk;
        snapshot.mirrorHint=cart.mirrorHint;snapshot.saveHint=cart.saveHint;
        snapshot.operation=cart.operation;snapshot.clockOk=cart.clockOk;
        snapshot.clockSampleMs=cart.clockSampleMs;snapshot.timing=cart.timing;
        snapshot.session=cart.session;snapshot.readback=cart.readback;
        snapshot.uiSingle=cart.uiSingle;snapshot.uiRussian=cart.uiRussian;
        snapshot.uiSwitches=cart.uiSwitches;snapshot.sdCacheBypass=sdCacheBypass;
        return formatReport(snapshot,hasRom?&selected:nullptr,copyInitial);
    }
    return formatReport(cart,hasRom?&selected:nullptr,copyInitial);
}
static void rawReport(){
    auto raw=currentReport();
    raw="SD: "+std::string(reportStage)+" errno "+std::to_string(reportError)+"\n"+raw;
    raw="TXT attempts "+std::to_string(receipt.attempts)+" first errno "+std::to_string(receipt.firstError)+"\n"+raw;
    std::vector<std::string> lines;std::string line;
    for(char ch:raw){if(ch=='\r')continue;if(ch=='\n'){lines.push_back(line);line.clear();continue;}if(line.size()==32){lines.push_back(line);line.clear();}line+=ch;}
    if(!line.empty())lines.push_back(line);
    unsigned page=0,pages=(lines.size()+14)/15;
    for(;;){
        iprintf("\x1b[2JReport %u/%u\n",page+1,pages);
        for(unsigned i=0;i<15&&page*15+i<lines.size();++i)iprintf("\x1b[%u;0H%s",i+1,lines[page*15+i].c_str());
        iprintf("\x1b[17;0H%s",tr("ВВЕРХ/ВНИЗ: листать  B: назад","UP/DOWN: page  B: back"));
        unsigned k=getKey();if(k&(KEY_B|KEY_A))break;if((k&KEY_UP)&&page) --page;if((k&KEY_DOWN)&&page+1<pages)++page;
    }
}
static void resultView(){
    for(;;){details();unsigned k=getKey();if(k&(KEY_A|KEY_B))return;if(k&KEY_X)rawReport();}
}
static bool report(bool show=true,bool suiteOutput=false,bool manualExport=false){
    const bool first=!strcmp(cart.session.initialReport,"NOT_RUN");
    const char* copyInitial=manualExport&&!first?cart.session.initialReport:nullptr;
    if(show)iprintf(tr("\x1b[2JСохранение отчёта...\nНе выключать питание.\n","\x1b[2JSaving report...\nDo not power off.\n"));
    reportError=0;reportStage="start";
    receipt={};reportMs=0;
    if(!sdReady){lastReport="SD error";reportStage="not mounted";reportError=EIO;if(first)cart.session.initialReport="FAIL";return false;}
    cart.clockOk=clockOk;cart.clockSampleMs=clockSampleMs;
    cart.uiSingle=singleScreen();cart.uiSwitches=screenSwitchCount();cart.uiRussian=russianUi();
    uint32_t t=bus.clockMs();
    bool ok=suiteOutput?writeSuiteReport(path(""),currentReport(),receipt):writeNumbered(path(""),currentReport(copyInitial),receipt,
        storeTxt,cart.session.priorValid?&cart.session:nullptr);
    reportMs=bus.clockMs()-t;
    lastReport=receipt.name;reportStage=receipt.stage;reportError=receipt.error;
    if(first)cart.session.initialReport=ok?"PASS":"FAIL";
    return ok;
}
// The menu always re-exports to a separate B/R pair, never a replacement S.
static bool saveReportCopy(){return report(true,false,true);}
static void sdTest(){
    iprintf("%s",tr("\x1b[2JТест microSD\nROM и SAVE не изменяются.\n\nA: создать 10 тестовых TXT\nX: сверить последнюю серию\nB: назад",
        "\x1b[2JmicroSD test\nROM and SAVE stay unchanged.\n\nA: create 10 test TXT files\nX: verify last batch\nB: back"));
    for(;;){
        unsigned k=getKey();if(k&KEY_B)return;
        if(!(k&(KEY_A|KEY_X)))continue;
        bool create=k&KEY_A;
        iprintf("%s",tr("\x1b[2JТест SD. Не выключать DS.","\x1b[2JSD test. Do not power off."));
        Receipt t;unsigned count;
        bool ok=sdBatch(path(""),create,t,count);
        iprintf("\x1b[2JmicroSD %u/10  %s\n%s\n",count,ok?"OK":"FAIL",t.name.c_str());
        if(!ok)iprintf("%s (%d)\n",t.stage,t.error);
        else if(create)iprintf("%s",tr("Выйдите через B до конца.\nПосле перезапуска здесь X.\n","Exit fully with B.\nAfter reboot use X here.\n"));
        else iprintf("%s",tr("Все файлы совпали.\n","All files match.\n"));
        waitKey();return;
    }
}
static void result(){report();resultView();}
static void progress(const char* what,uint32_t done,uint32_t total){
    static std::string lastStage;static unsigned lastPercent=101;
    pollControls();
    unsigned percent=total?unsigned(uint64_t(done)*100/total):0;
    if(percent>100)percent=100;
    if(done&&lastStage==what&&lastPercent==percent)return;
    lastStage=what;lastPercent=percent;
    const char* label=what;
    if(!strcmp(what,"READ ROM"))label=tr("Чтение ROM с SD","Reading ROM from SD");
    else if(!strcmp(what,"CHECK ROM"))label=tr("Проверка файла ROM","Checking ROM file");
    else if(!strcmp(what,"WRITE"))label=tr("Запись ROM","Writing ROM");
    else if(!strcmp(what,"BUFFER PROBE"))label=tr("Проверка буфера","Buffer probe");
    else if(!strcmp(what,"WORD FALLBACK"))label=tr("Переход на запись слов","Switching to word write");
    else if(!strcmp(what,"READBACK"))label=tr("Сверка картриджа с файлом","Comparing cartridge with file");
    else if(!strcmp(what,"VERIFY"))label=tr("Проверка записи","Verifying ROM");
    else if(!strcmp(what,"NOR MARK"))label=tr("Проверка адресов NOR","Testing NOR addresses");
    else if(!strcmp(what,"SAVE"))label=tr("Проверка SAVE","Testing SAVE");
    else if(!strcmp(what,"SAVE CLEAR"))label=tr("Очистка SAVE","Initializing SAVE");
    char bar[21];for(unsigned i=0;i<20;++i)bar[i]=i<percent/5?'=':'-';bar[20]=0;
    iprintf("\x1b[5;0H                                \x1b[5;0H%s",label);
    iprintf("\x1b[7;0H[%s] %3u%%",bar,percent);
    iprintf("\x1b[9;0H                                \x1b[9;0H%s",!strcmp(what,"SAVE CLEAR")&&!done?tr("B: удерживать до остановки","B: hold until stop"):tr("Пожалуйста, подождите","Please wait..."));
}
static bool idScan(bool sampleSave=true){
    cart=inspect(bus,true,&extraProfiles,sampleSave);cart.probeLog+=std::string("B2SCART.TXT: ")+profileFileState+"\n";fault=!cart.restored;cart.operation="JEDEC/CFI scan";return !fault;
}
static void scanNor(){
    if(!confirm(tr("Только перезаписываемый\nGBA-картридж.\nНе оригинальный Nintendo.\nКоманды JEDEC/CFI.","Rewritable GBA cart only.\nNot an original Nintendo cart.\nJEDEC/CFI commands.")))return;
    iprintf(tr("\x1b[2JСканирование NOR...\n","\x1b[2JScanning NOR...\n"));idScan();result();
}
static bool blockedNorWindow(){
    if(cart.cfi.bytes!=MaxRom||norWindowSafe(cart))return false;
    playAlert(Alert::Error);
    iprintf(tr("\x1b[2J32 МиБ: запись запрещена.\nНет проверки SRAM/FLASH\nили возможна EEPROM.\n","\x1b[2J32 MiB: write blocked.\nSRAM/FLASH not verified\nor EEPROM may be present.\n"));
    waitKey();return true;
}
static void activeNor(bool full){
    if(!confirm(full?tr("ПОЛНЫЙ NOR-тест.\nСотрёт старую игру.\nМожет идти очень долго.\nТолько обычная линейная NOR.\nНе отключать питание.","FULL NOR TEST.\nOld game will be erased.\nMay take a long time.\nLinear NOR carts only.\nDo not power off."):tr("Тест адресов NOR.\nСотрёт старую игру.\nТолько обычная линейная NOR.\nНе оригинал или мультикарт.","NOR address test.\nOld game will be erased.\nLinear NOR carts only.\nNo original carts or multicarts.")))return;
    if(!cart.commanded&&!idScan()){result();return;}
    if(blockedNorWindow())return;
    iprintf(tr("\x1b[2JПроверка NOR...\nНе отключать питание.\n","\x1b[2JTesting NOR...\nDo not power off.\n"));
    uint64_t t0=tickGetCount();bool ok=testNor(bus,cart,full,progress);cart.romTest.elapsedMs=(tickGetCount()-t0)*1000/TICK_FREQ;cart.operation=cart.romTest.reason;
    if(!ok)iprintf(tr("\nNOR: тест не пройден\n","\nNOR test failed\n"));
    result();
}
static void activeSave(unsigned mode){
    // FLASH ID writes through to linear SRAM. No DS path currently binds
    // independent protocol evidence and a verified backup to this insertion.
    if(mode!=0){
        iprintf("%s",tr("\x1b[2JSAVE: тип не подтверждён\nНет проверенной копии SAVE.\nТест заблокирован.\n",
                        "\x1b[2JSAVE: type unverified\nNo verified SAVE backup.\nTest blocked.\n"));
        waitKey();return;
    }
    if(!confirm(tr("Только SRAM / FRAM SAVE.\nСтарые сохранения уничтожатся.","SRAM / FRAM SAVE only.\nOld saves will be erased.")))return;
    iprintf(tr("\x1b[2JПроверка SAVE...\nНе отключать питание.\n","\x1b[2JTesting SAVE...\nDo not power off.\n"));
    uint64_t t0=tickGetCount();
    cart.saveTrace={};cart.save=testSram(bus,cart.saveTest,progress);
    cart.saveTest.elapsedMs=(tickGetCount()-t0)*1000/TICK_FREQ;
    cart.operation=cart.saveTest.reason;result();
}
static void activeEeprom(){
    if(!confirm(tr("Только известная EEPROM.\nНе SRAM / FLASH и не оригинал.\nСтарые данные уничтожатся.\nПротокол не проверен на DS.","Known EEPROM only.\nNot SRAM/FLASH or original.\nOld saves will be erased.\nDS protocol not hardware tested.")))return;
    iprintf(tr("\x1b[2JРазмер EEPROM известен?\nA: 512 байт (4 Кбит)\nX: 8 КБ (64 Кбит)\nB: отмена\n","\x1b[2JKnown EEPROM size?\nA: 512 B (4 Kbit)\nX: 8 KiB (64 Kbit)\nB: cancel\n"));
    uint32_t bytes=0;while(!bytes){unsigned k=getKey();if(k&KEY_B)return;if(k&KEY_A)bytes=512;if(k&KEY_X)bytes=8192;}
    iprintf(tr("\x1b[2JТест EEPROM...\nНе отключать питание.\n","\x1b[2JTesting EEPROM...\nDo not power off.\n"));
    uint64_t t0=tickGetCount();cart.saveTrace={};cart.save=testEeprom(bus,bytes,cart.saveTest,progress);
    cart.saveTest.elapsedMs=(tickGetCount()-t0)*1000/TICK_FREQ;cart.operation=cart.saveTest.reason;result();
}
static bool pickRom(){
    if(!base.empty()&&chdir(base.c_str())!=0){
        iprintf("%s",tr("\x1b[2JОшибка папки SD","\x1b[2JSD directory error"));waitKey();return false;
    }
    const auto p=browseForFile({".gba"},cart.romLimit,cart.capacityUncertain);
    if(p.empty())return false;
    cart.timing={};cart.readback={};cart.session={};filename=p;
    cart.session.readOnly=true;cart.session.mode="analysis";
    selected={};hasRom=false;cart.programmed=false;cart.writeTrace={};
    receipt={};lastReport.clear();reportError=0;reportMs=0;reportStage="not requested";
    iprintf("%s",tr("\x1b[2JАнализ ROM\n\nТолько чтение файла",
                    "\x1b[2JROM analysis\n\nFile read only"));
    progress("READ ROM",0,0);
    FILE* f=fopen(filename.c_str(),"rb");
    selected=analyzeRom(f,progress);
    const bool opened=f!=nullptr;
    if(f&&!closeSource(f))selected.ok=false;
    hasRom=selected.ok;
    cart.operation=hasRom?"file analysis complete":"file analysis failed";
    cart.session.stages=hasRom?"SESSION_FILE_READ=PASS\n":"SESSION_FILE_READ=FAIL\n";
    iprintf("\x1b[9;0H                                \x1b[9;0H");
    if(!hasRom){
        iprintf("%s",!opened?tr("Не удалось открыть файл","File open failed"):
            cart.session.sourceCloseError?tr("Ошибка закрытия ROM","ROM close error"):
            !selected.bytes?tr("Размер ROM или ошибка SD","Invalid size or SD error"):
            !selected.headerOk?tr("Заголовок ROM или ошибка SD","Invalid header or SD error"):
            tr("Ошибка чтения SD","SD read error"));
        selected={};
    }else{
        iprintf(tr("Игра: %.12s\nРазмер: %lu байт\nCRC32: %08lX\n",
                   "Game: %.12s\nSize: %lu bytes\nCRC32: %08lX\n"),
                   selected.title,(unsigned long)selected.bytes,(unsigned long)selected.crc);
        iprintf("SAVE: %s\n",saveName(selected.save.type));
        if(selected.save.bytes)iprintf(tr("SAVE: %lu байт","SAVE: %lu bytes"),(unsigned long)selected.save.bytes);
        iprintf("\n%s\n",selected.exactDb?tr("База: CRC и размер","Database: CRC and size"):
            selected.save.type==SaveType::Unknown?tr("Тип SAVE не определён","SAVE type unknown"):
            tr("SAVE по метке ROM","SAVE from ROM marker"));
        iprintf("%s",selected.rtcHint?tr("RTC: запись запрещена","RTC: write blocked"):fitRu(compatibility(cart,selected)));
    }
    iprintf("\x1b[17;0H%s",tr("Картридж не изменён","Cartridge unchanged"));
    iprintf("\x1b[18;0H%s",tr("A/B: назад   SELECT: экран","A/B: back   SELECT: screen"));
    for(;;)if(getKey()&(KEY_A|KEY_B))return hasRom;
}
static void flash(){
    if(hasRom&&blockedNorWindow())return;
    if(!hasRom||!canProgram(cart,selected)){playAlert(Alert::Error);iprintf(tr("\x1b[2JЗапись не разрешена.\nНужны активный NOR-тест,\nсовместимый ROM и SAVE.\nНеизвестные платы запрещены.\n","\x1b[2JProgramming blocked.\nActive NOR test required.\nROM and SAVE must match.\nUnknown boards blocked.\n"));waitKey();return;}
    if(!confirm(tr("ЭКСПЕРИМЕНТАЛЬНАЯ ЗАПИСЬ\nСтарые данные уничтожатся.\nТолько тестовый картридж.\nНе отключать питание.","EXPERIMENTAL PROGRAMMING\nOld data will be erased.\nTest cartridges only.\nDo not power off.")))return;
    bool buffered=false;
    if(canBuffer(cart)){
        iprintf(tr("\x1b[2JСпособ записи\nA: по словам (рекомендуется)\nX: буфер после пробы\nB: отмена\n","\x1b[2JWrite mode\nA: word (recommended)\nX: buffer after probe\nB: cancel\n"));
        for(;;){unsigned k=getKey();if(k&KEY_B)return;if(k&KEY_A)break;if(k&KEY_X){buffered=true;break;}}
    }
    // Only a confirmed attempt supersedes the previous session, even if open fails.
    cart.readback={};cart.timing={};cart.session={};cart.session.mode="manual_write";
    FILE* f=fopen(filename.c_str(),"rb");const bool opened=f!=nullptr;const char* reason="open failed";
    iprintf(tr("\x1b[2JЗапись игры...\nНе отключать питание.\n","\x1b[2JProgramming game...\nDo not power off.\n"));
    cart.writeTrace={};if(!buffered)cart.writeTrace.mode="manual word";
    beginWrite();
    cart.programmed=f&&programRom(bus,cart,f,selected,progress,reason,buffered,nullptr,buffered?&cart.writeTrace:nullptr,nullptr,&writeStop);
    if(writeStop.norChanged){
        // Drop all admission evidence. Only reports remain available until restart.
        cart.commanded=false;cart.restored=false;cart.capacityUncertain=true;
        cart.romTest.passed=false;cart.saveTest.passed=false;cart.save.tested=false;
        fault=true;
    }
    cart.session.manualRomResult=cart.programmed?"PASS":!opened?"SKIP":writeStop.stopped?"CANCELLED":"FAIL";
    if(f&&!closeSource(f)&&cart.programmed){cart.programmed=false;reason="source close failed";}
    if(cart.programmed&&stopWrite(&writeStop))cart.programmed=false;
    if(cart.programmed&&selected.save.type!=SaveType::None){
        progress("SAVE CLEAR",0,1);
        if(stopWrite(&writeStop))cart.programmed=false;
        else{
            auto& init=cart.session.saveInit;
            if(cart.save.type==SaveType::Eeprom4K||cart.save.type==SaveType::Eeprom64K){
                // Only a previously tested, correctly sized EEPROM may
                // reach this path; all original ROM/NOR gates remain.
                if(canClearSave(cart.save))
                    init=clearEepromChecked(bus,cart.save.bytes,progress,&writeStop);
                else init.attempted=true;
            }else{
                init.attempted=true;
                init.passed=clearSave(bus,cart.save); // never interrupt a SAVE command
            }
            if(init.passed)progress("SAVE CLEAR",1,1);
            init.stopRequested=stopWrite(&writeStop);
            if(init.cancelled){cart.programmed=false;reason="SAVE init cancelled";}
            else if(!init.passed){cart.programmed=false;reason="SAVE init failed";}
            else if(init.stopRequested)cart.programmed=false;
        }
    }
    cart.operation=reason;if(!cart.programmed)cart.romTest.passed=false;
    finishWrite();
    auto& session=cart.session;
    const bool realError=!opened||!strcmp(session.manualRomResult,"FAIL")||
        session.sourceCloseError||session.saveInit.failed();
    session.manualStop=writeStop.stopped;
    session.manualResult=cart.programmed?"PASS":realError?"FAIL":session.manualStop?"CANCELLED":"FAIL";
    bool saved=report();notifyWrite(cart.programmed,saved);resultView();
}
static QuickDashboard quickDash;
static SessionMode runMode=SessionMode::QuickWrite;
static bool sdGateRunning=false;
static unsigned sdCreateProgress=0,sdVerifyProgress=0;
static_assert(QuickCount==10);
static uint32_t autoStart=0;
static uint64_t quickStart[QuickCount]={};
static NorPassEta norEta;
static void showNorTime(uint32_t done,uint32_t total){
    if(!clockOk)return;
    const auto ticks=tickGetCount()-quickStart[unsigned(QuickStage::Nor)];
    const uint32_t ms=uint32_t(ticks*1000/TICK_FREQ);
    const auto left=norEta.sample(done,total,ms);
    const auto elapsed=ms/1000;
    // Fixed columns keep the glyph cache effective and remove stale digits.
    iprintf("\x1b[13;0HNOR %02lu:%02lu   ",(unsigned long)(elapsed/60),(unsigned long)(elapsed%60));
    if(left){
        const char* pad=left>=60000?"":left>=6000?" ":"  ";
        iprintf(tr("\x1b[13;12HПроход ещё ~%02lu:%02lu%s","\x1b[13;12HPass left  ~%02lu:%02lu%s"),
                (unsigned long)(left/60),(unsigned long)(left%60),pad);
    }else iprintf("\x1b[13;12H                   ");
}
static void quickElapsed(QuickStage stage){
    uint32_t ms=uint32_t((tickGetCount()-quickStart[unsigned(stage)])*1000/TICK_FREQ);
    cart.timing.stageMs[unsigned(stage)]=ms;
    if(stage==QuickStage::ReadSD)cart.timing.readMs=ms;
    if(stage==QuickStage::Save)cart.saveTest.elapsedMs=ms;
    else if(stage==QuickStage::Nor)cart.romTest.elapsedMs=ms;
    else if(stage==QuickStage::Write)cart.writeTrace.elapsedMs=ms;
}
static const char* quickLabel(QuickStage stage){
    const char* ru[]={"Чтение SD","Чип NOR","Проверка ROM","SAVE: тест","NOR+ёмк. быст.","Запись игры","Контроль ROM","Очистка SAVE","Сверка ROM/CRC","Отчёт на SD"};
    const char* en[]={"Read SD","NOR chip","Check file","SAVE test","NOR+cap. quick","Write game","Verify ROM","Init SAVE","Compare ROM/CRC","SD report"};
    return tr(ru[unsigned(stage)],en[unsigned(stage)]);
}
static void quickDrawLine(QuickStage stage){
    if(!stageRequired(runMode,stage))return;
    unsigned row=2;
    for(unsigned i=0;i<unsigned(stage);++i)if(stageRequired(runMode,QuickStage(i)))++row;
    const auto& l=quickDash.lines[unsigned(stage)];
    iprintf("\x1b[%u;0H                                \x1b[%u;0H%s",row,row,quickLabel(stage));
    char bar[9];for(unsigned i=0;i<8;++i)bar[i]=l.percent*8/100>i?'=':'-';bar[8]=0;
    iprintf("\x1b[%u;15H[%s]",row,bar);
    iprintf("\x1b[%u;26H",row);
    switch(l.state){
        case QuickState::Pending:iprintf("--");break;
        case QuickState::Running:iprintf("%3u%%",l.percent);break;
        case QuickState::Passed:iprintf("OK");break;
        case QuickState::Failed:iprintf(tr("СБОЙ","FAIL"));break;
        case QuickState::Skipped:iprintf(tr("ПРОП","SKIP"));break;
    }
}
static void drawSessionHeader(){
    if(isSuite(runMode)){
        iprintf("\x1b[1;0H                                \x1b[1;0H");
        if(runMode==SessionMode::Review)iprintf("SD: %u/10 %s",sdVerifyProgress,sdGateRunning?"...":cart.session.sdPassed?"OK":"FAIL");
        else if(sdGateRunning)iprintf("SD: %u/10 + %u/10",sdCreateProgress,sdVerifyProgress);
        else if(cart.session.sdAttempted)iprintf("SD: %u/10 + %u/10 %s",cart.session.sdCreated,cart.session.sdVerified,cart.session.sdPassed?"OK":"FAIL");
        else iprintf("SD: --");
        iprintf("\x1b[1;25H%s",clockOk?"T:OK":"T:FAIL");
    }else iprintf(tr("\x1b[1;0H%.12s | %lu КБ","\x1b[1;0H%.12s | %lu KiB"),selected.title,(unsigned long)(selected.bytes/KiB));
}
static void quickDrawAll(){
    iprintf("\x1b[2J%s",runMode==SessionMode::Review?tr("Повторная сверка","Recheck previous suite"):isSuite(runMode)?tr("Комплексная проверка","Combined verification"):
        writesCart(runMode)?tr("Автозапись и проверка","Auto write and verify"):tr("Сверка картриджа с файлом","Compare cartridge with file"));
    drawSessionHeader();
    for(unsigned i=0;i<QuickCount;++i)quickDrawLine(QuickStage(i));
    iprintf("\x1b[14;0H%s",writesCart(runMode)?tr("Не отключать питание","Do not power off"):tr("ROM и SAVE не изменяются","ROM and SAVE stay unchanged"));
    if(!writesCart(runMode))iprintf("\x1b[15;0H%s",sdCacheLabel());
}
static void quickSdProgress(const char* phase,uint32_t done,uint32_t total){
    (void)total;
    pollControls();
    if(!strcmp(phase,"SD CREATE"))sdCreateProgress=done;
    else if(!strcmp(phase,"SD VERIFY"))sdVerifyProgress=done;
    drawSessionHeader();
}
static void quickEvent(QuickStage stage,QuickState state){
    auto old=quickDash.lines[unsigned(stage)].state;
    if(state==QuickState::Running&&old!=state)quickStart[unsigned(stage)]=tickGetCount();
    if(old==QuickState::Running&&(state==QuickState::Passed||state==QuickState::Failed))quickElapsed(stage);
    if(stage==QuickStage::Nor){
        norEta={};
        iprintf("\x1b[12;0H                                \x1b[13;0H                                ");
    }
    if(state==QuickState::Running)iprintf("\x1b[13;0H                                ");
    // NOR preparation covers all sectors even when the ROM is tiny.
    // Aborted sessions can go straight to Report without a NOR end event.
    if(runMode==SessionMode::QuickWrite){
        if(stage==QuickStage::Nor&&state==QuickState::Running)
            iprintf("\x1b[16;0H%s",tr("Проверка всех секторов NOR","Checking all NOR sectors"));
        else if(stage==QuickStage::Nor||(stage==QuickStage::Report&&state==QuickState::Running))
            iprintf("\x1b[16;0H                                ");
    }
    if(quickDash.mark(stage,state))quickDrawLine(stage);
    if(stage==QuickStage::ReadSD&&state==QuickState::Passed){
        hasRom=selected.ok;
        drawSessionHeader();
    }
}
static void quickNorDetail(NorStep step,uint32_t done,uint32_t total){
    if(!writesCart(runMode)||writeStop.requested||
       quickDash.lines[unsigned(QuickStage::Nor)].state!=QuickState::Running)return;
    showNorTime(done,total);
    if(!done){
        const char* label="";
        switch(step){
            case NorStep::EraseMark:label=tr("Стир. + метки 1","Erase + marks 1");break;
            case NorStep::MarkFirst:label=tr("Метки 1","Markers 1");break;
            case NorStep::MarkSecond:label=tr("Метки 2","Markers 2");break;
            case NorStep::EraseSecond:label=tr("Стир. + метки 2","Erase + marks 2");break;
            case NorStep::Mapping:label=tr("Проверка адресов NOR","Checking NOR addresses");break;
            case NorStep::Verify:label=tr("Сверка NOR","Verify NOR");break;
        }
        iprintf("\x1b[12;0H                                \x1b[12;0H%s",label);
    }
    if(!done&&total)iprintf("\x1b[12;16H%s",tr("сект.","sect."));
    // Fixed column, up to 1024/1024. Only changed glyphs are painted.
    if(total)iprintf("\x1b[12;22H%4lu/%lu",(unsigned long)done,(unsigned long)total);
}
static void quickProgress(const char* what,uint32_t done,uint32_t total){
    pollControls();
    QuickStage stage;
    if(!strcmp(what,"READ ROM"))stage=QuickStage::ReadSD;
    else if(!strcmp(what,"CHECK ROM")){
        stage=quickDash.lines[unsigned(QuickStage::Write)].state==QuickState::Running?QuickStage::Write:QuickStage::File;
        if(stage==QuickStage::Write){
            if(!done)iprintf("\x1b[12;0H                                \x1b[12;0H%s",tr("Проверка файла перед записью","Rechecking file before write"));
            return;
        }
    }
    else if(!strcmp(what,"SAVE")||!strcmp(what,"SAVE QUICK")||!strcmp(what,"SAVE FULL")||!strcmp(what,"SAVE RECHECK")){
        stage=QuickStage::Save;
        if(!strcmp(what,"SAVE FULL"))iprintf("\x1b[12;0H                                \x1b[12;0H%s",tr("SAVE: полный тест","SAVE: full test"));
        else if(!strcmp(what,"SAVE RECHECK"))iprintf("\x1b[12;0H                                \x1b[12;0H%s",tr("SAVE: повтор теста","SAVE: recheck"));
        else if(!strcmp(what,"SAVE QUICK"))iprintf("\x1b[12;0H                                \x1b[12;0H%s",tr("SAVE: быстрый тест","SAVE: quick test"));
    }
    else if(!strcmp(what,"NOR MARK"))stage=QuickStage::Nor;
    else if(!strcmp(what,"WRITE")||!strcmp(what,"BUFFER PROBE")||!strcmp(what,"WORD FALLBACK")){
        stage=QuickStage::Write;
        const char* label=!strcmp(what,"BUFFER PROBE")?tr("Проба буфера","Buffer probe"):
             !strcmp(cart.writeTrace.mode,"buffered")?tr("Запись: буферная","Write: buffered"):
             !strcmp(cart.writeTrace.mode,"buffer then word")?tr("Запись: переход на слова","Write: fallback to word"):
             tr("Запись: по словам","Write: word");
        // Clear the line by cells, not UTF-8 byte width.
        if(done==0||!strcmp(what,"WORD FALLBACK"))iprintf("\x1b[12;0H                                \x1b[12;0H%s",label);
    }
    else if(!strcmp(what,"VERIFY"))stage=QuickStage::Verify;
    else if(!strcmp(what,"SAVE CLEAR")){
        stage=QuickStage::Init;
        if(!done)iprintf("\x1b[12;0H                                \x1b[12;0H%s",tr("B: удерживать до остановки","B: hold until stop"));
    }
    else if(!strcmp(what,"READBACK"))stage=QuickStage::Readback;
    else return;
    if(quickDash.update(stage,done,total)){
        quickDrawLine(stage);
        // NOR detail reports actual sectors in this pass. The aggregate
        // percentage mixes different operations and cannot predict time.
        if(stage==QuickStage::Nor||(writeStop.requested&&writing))return;
        uint32_t ms=uint32_t((tickGetCount()-quickStart[unsigned(stage)])*1000/TICK_FREQ);
        auto eta=etaSec(done,total,ms);
        bool bytes=stage==QuickStage::ReadSD||stage==QuickStage::File||stage==QuickStage::Write||
                   stage==QuickStage::Verify||stage==QuickStage::Readback;
        iprintf("\x1b[13;0H                                \x1b[13;0H");
        if(bytes&&ms>=500)iprintf(tr("%lu КиБ/с  ","%lu KiB/s  "),(unsigned long)rateKiB(done,ms));
        if(eta)iprintf(tr("этап ~%lu с","stage ~%lu s"),(unsigned long)eta);
    }
}
static void showNorStop(){
    const auto seconds=cart.timing.stageMs[unsigned(QuickStage::Nor)]/1000;
    iprintf("\x1b[12;0HNOR %02lu:%02lu",(unsigned long)(seconds/60),(unsigned long)(seconds%60));
    if(norEta.count)
        iprintf(tr("\x1b[12;13Hсект. %lu/%lu","\x1b[12;13Hsect. %lu/%lu"),
                (unsigned long)norEta.previous,(unsigned long)norEta.count);
}
static bool quickStagesOk(bool includeReport=true){
    uint32_t mask=requiredStages(runMode);
    if(!includeReport)mask&=~stageBit(QuickStage::Report);
    if(writesCart(runMode)&&hasRom&&explicitNoSave(selected)){
        if(quickDash.lines[unsigned(QuickStage::Save)].state!=QuickState::Skipped||
           quickDash.lines[unsigned(QuickStage::Init)].state!=QuickState::Skipped||
           cart.saveTest.attempted||cart.session.saveInit.attempted)return false;
        mask&=~(stageBit(QuickStage::Save)|stageBit(QuickStage::Init));
    }
    return quickDash.completed(mask);
}
// The first automatic report remains FAIL even if a later B/R copy succeeds.
static bool canRetryReport(){
    return quickDash.lines[unsigned(QuickStage::Report)].state==QuickState::Failed&&
        reportError&&strncmp(reportStage,"S ",2)!=0;
}
static void quickFinished(){
    const bool success=sourceClosedOk()&&quickStagesOk()&&(!isSuite(runMode)||(clockOk&&cart.session.sdPassed));
    const char* mode=cart.writeTrace.mode;
    iprintf("\x1b[12;0H                                \x1b[12;0H");
    if(runMode==SessionMode::Review&&!cart.session.sdPassed)
        iprintf("%s",!strcmp(cart.session.sdStage,"no suite")?tr("Нет отчёта серии","No suite report"):tr("Ошибка прошлой серии. X: инфо","Previous suite failed. X: info"));
    else if(runMode==SessionMode::Review&&hasRom&&!cart.session.priorMatched)
        iprintf("%s",tr("Выбран другой ROM","Different ROM selected"));
    else if(isSuite(runMode)&&!cart.session.sdPassed)
        iprintf("%s",tr("SD: сбой, запись не начата","SD failed; no cart writes"));
    else if(!writesCart(runMode)){
        if(!hasRom)iprintf("%s",tr("Ошибка ROM или SD","ROM or SD error"));
        else if(cart.readback.complete)iprintf(tr("Отличий: %lu байт","Differences: %lu bytes"),(unsigned long)cart.readback.badBytes);
        else iprintf("%s",tr("Сверка не завершена","Compare incomplete"));
        if(hasRom)iprintf("\x1b[8;0H%.12s | %luK",selected.title,(unsigned long)(selected.bytes/KiB));
        if(cart.readback.complete)iprintf("\x1b[9;0HCRC %08lX / %08lX",(unsigned long)selected.crc,(unsigned long)cart.readback.cartCrc);
        if(cart.readback.complete&&cart.readback.fileCrc!=cart.readback.expectedCrc)
            iprintf("\x1b[10;0H%s",tr("Файл изменился на SD","SD source changed"));
        else if(cart.readback.badBytes)
            iprintf(tr("\x1b[10;0HПервое отличие: %08lX","\x1b[10;0HFirst mismatch: %08lX"),(unsigned long)cart.readback.firstBad);
    }else if(cart.readback.attempted&&!cart.readback.passed&&!writeStop.stopped)
        iprintf("%s",tr("Сбой сверки после записи","Post-write compare failed"));
    else if(writeStop.stopped&&!strcmp(cart.timing.prep.status,"cancelled"))showNorStop();
    else if(strcmp(mode,"not started"))iprintf("%s",
        !strcmp(mode,"buffered")?tr("Запись: буферная","Write: buffered"):
        !strcmp(mode,"buffer then word")?tr("Запись: буфер -> слова","Write: buffer -> word"):
        tr("Запись: по словам","Write: word"));
    else if(!hasRom)iprintf("%s",tr("Ошибка ROM или SD","ROM or SD error"));
    else if(selected.rtcHint)iprintf("%s",tr("RTC: запись запрещена","RTC blocked"));
    else if(cart.operation=="quick: source changed before preparation")
        iprintf("%s",tr("ROM изменён / ошибка SD","ROM changed / SD error"));
    else if(cart.operation=="quick: no SAVE 32 MiB window blocked")
        iprintf("%s",tr("Без SAVE: 32 МиБ запрещено","No SAVE: 32 MiB blocked"));
    else if(selected.save.type!=SaveType::Sram&&!explicitNoSave(selected))
        iprintf("%s",tr("Авто: SRAM или без SAVE","Auto: SRAM or no SAVE"));
    if(cart.session.saveInit.failed())
        iprintf("\x1b[12;0H                                \x1b[12;0H%s",tr("Ошибка очистки SAVE","SAVE init error"));
    if(cart.session.sourceCloseError)
        iprintf("\x1b[12;0H                                \x1b[12;0H%s (%d)",tr("Ошибка закрытия ROM","ROM close error"),cart.session.sourceCloseError);
    iprintf("\x1b[13;0H                                \x1b[13;0H%s",success?tr("Все этапы выполнены","All stages passed"):tr("Есть незавершённые этапы","Some stages did not pass"));
    iprintf("\x1b[14;0H                                \x1b[14;0H%s",writesCart(runMode)?tr("Холодный старт: отдельно","Cold boot: separate test"):tr("ROM и SAVE не изменялись","ROM and SAVE unchanged"));
    if(writesCart(runMode)&&cart.readback.attempted&&!cart.readback.passed&&!writeStop.stopped)
        iprintf("\x1b[14;0H                                \x1b[14;0H%s",tr("ROM: нужен новый NOR-тест","ROM: new NOR test required"));
    if(writesCart(runMode))iprintf("\x1b[15;0H                                \x1b[15;0H%s",explicitNoSave(selected)?tr("SAVE: игре не нужен","SAVE not required by game"):tr("SAVE в игре: отдельно","In-game save: separate test"));
    if(writesCart(runMode)&&writeStop.stopped){
        iprintf("\x1b[13;0H                                \x1b[13;0H%s",cart.session.saveInit.failed()?tr("Ошибка SAVE; нажата B","SAVE failed; B pressed"):tr("Остановлено кнопкой B","Stopped by B"));
        iprintf("\x1b[14;0H                                \x1b[14;0H%s",tr("ROM/SAVE могут быть неполными","ROM/SAVE may be incomplete"));
    }
    const bool txtFailed=quickDash.lines[unsigned(QuickStage::Report)].state==QuickState::Failed;
    if(txtFailed&&!(writesCart(runMode)&&writeStop.stopped)){
        const char* rom=cart.readback.passed?"OK":cart.readback.complete?tr("СБОЙ","FAIL"):tr("нет итога","incomplete");
        iprintf("\x1b[13;0H                                \x1b[13;0HROM: %s | TXT: %s",rom,reportError?tr("СБОЙ","FAIL"):tr("копия OK","copy OK"));
    }
    if(reportError)iprintf("\x1b[16;0HSD: %.18s (%d)",reportStage,reportError);
    else iprintf("\x1b[16;0H%s %lu B %08lX",lastReport.c_str(),(unsigned long)receipt.bytes,(unsigned long)receipt.crc);
    if(txtFailed&&reportError&&!strncmp(reportStage,"S ",2))
        iprintf("\x1b[17;0H%s",tr("Сбой S. START: выход","S check failed. START: exit"));
    else if(canRetryReport())iprintf("\x1b[17;0H%s",tr("Y: Сохранить копию TXT (B/R)","Y: Save TXT copy (B/R)"));
    else if(txtFailed)showInitialReport(17);
    else iprintf(tr("\x1b[17;0HВсего %lu с  TXT %lu мс","\x1b[17;0HTotal %lu s  TXT %lu ms"),
        (unsigned long)((cart.timing.runMs+reportMs)/1000),(unsigned long)reportMs);
    iprintf("\x1b[18;0H%s",tr("B: назад X: детали START: выход","B: back  X: details  START: exit"));
}
static bool quickDetect(){
    Metrics initial=cart.timing;SessionTrace session=cart.session;
    bool scanned=idScan(!explicitNoSave(selected));cart.timing=initial;cart.session=session;return scanned;
}
static const char* stateName(QuickState s){
    switch(s){case QuickState::Passed:return "PASS";case QuickState::Failed:return "FAIL";
    case QuickState::Skipped:return "SKIP";case QuickState::Running:return "RUNNING";default:return "PENDING";}
}
static void recordSessionStages(){
    const char* names[]={"FILE_READ","DETECT","FILE_CHECK","SAVE","NOR","WRITE","VERIFY","INIT","READBACK","REPORT"};
    bool checksOk=sourceClosedOk()&&quickStagesOk(false)&&
        (!isSuite(runMode)||(clockOk&&cart.session.sdPassed));
    cart.session.stages=std::string("SESSION_checks=")+(checksOk?"PASS":"FAIL")+"\n";
    for(unsigned i=0;i<QuickCount;++i)
        cart.session.stages+=std::string("SESSION_")+names[i]+"="+stateName(quickDash.lines[i].state)+"\n";
}
static void runSession(SessionMode mode){
    const bool write=writesCart(mode);
    if(fault||(write&&(!clockOk||sdCacheBypass)))return;
    if(!base.empty()&&chdir(base.c_str())!=0){iprintf("%s","\x1b[2JSD: chdir error");waitKey();return;}
    QuickChoice intent=QuickChoice::None;
    const bool quick=mode==SessionMode::QuickWrite;
    auto chosen=browseForFile({".gba"},cart.romLimit,cart.capacityUncertain,write,quick?&intent:nullptr);
    if(chosen.empty()||(quick&&intent!=QuickChoice::Direct))return;
    filename=chosen;selected={};hasRom=false;
    if(write)cart=Cart{};
    else {cart.timing={};cart.readback={};cart.programmed=false;cart.writeTrace={};}
    cart.session={};cart.session.mode=sessionName(mode);cart.session.readOnly=!write;cart.timing.active=true;
    cart.session.quickDirect=quick&&intent==QuickChoice::Direct;
    runMode=mode;quickDash.prepare(mode);sdCreateProgress=sdVerifyProgress=0;sdGateRunning=false;
    autoStart=bus.clockMs();quickDrawAll();
    if(write)beginWrite();
    bool gate=true;
    if(isSuite(mode)){
        uint32_t t=bus.clockMs();sdGateRunning=true;
        gate=mode==SessionMode::Review?reviewSuite(path(""),cart.session,quickSdProgress):
            sdSessionCheck(path(""),cart.session,quickSdProgress);
        sdGateRunning=false;cart.session.sdMs=bus.clockMs()-t;
        drawSessionHeader();
        if(!gate){cart.operation="suite: SD gate failed; no cart writes";}
        // A clock failure never authorizes destructive work (also checked
        // before the destructive picker). A read-only suite may still run.
    }
    if(gate&&(!write||!stopWrite(&writeStop))){
        FILE* f=fopen(filename.c_str(),"rb");bool ok=false;
        if(write){
            ok=quickProgramSramFromFile(bus,cart,f,selected,quickProgress,quickEvent,quickDetect,&writeStop,quickNorDetail);
            hasRom=selected.ok;
        }else{
            quickEvent(QuickStage::ReadSD,QuickState::Running);
            selected=analyzeRom(f,quickProgress);hasRom=selected.ok;
            ok=selected.ok;
            if(mode==SessionMode::Review){
                cart.session.priorMatched=ok&&selected.bytes==cart.session.priorBytes&&selected.crc==cart.session.priorCrc;
                ok=cart.session.priorMatched;
            }
            quickEvent(QuickStage::ReadSD,ok?QuickState::Passed:QuickState::Failed);
            cart.operation=ok?"read-only comparison started":hasRom?"read-only: source differs from previous suite":"read-only: source invalid";
        }
        if(ok){
            quickEvent(QuickStage::Readback,QuickState::Running);
            cart.readback=compareRom(bus,cart,f,selected,quickProgress,write?&writeStop:nullptr);
            quickEvent(QuickStage::Readback,cart.readback.passed?QuickState::Passed:QuickState::Failed);
            if(!write)cart.operation=std::string("read-only: ")+cart.readback.reason;
            else if(!cart.readback.passed){
                // VERIFY is evidence of an earlier pass, not of the final
                // outcome. Revoke the cached manual programming admission
                // before returning to the menu; only a new NOR test can
                // restore it. Never auto-retry or repeat SAVE initialization.
                cart.programmed=false;
                cart.romTest.passed=false;
                cart.romTest.reason="NOR evidence invalidated after readback failure";
                cart.operation=std::string("post-write readback: ")+cart.readback.reason;
            }
        }
        if(f&&!closeSource(f)){
            if(ok&&cart.readback.passed)cart.operation="source close failed";
            if(write){cart.programmed=false;cart.romTest.passed=false;}
        }
    }
    for(unsigned i=0;i<unsigned(QuickStage::Report);++i)
        if(quickDash.lines[i].state==QuickState::Running)quickElapsed(QuickStage(i));
    if(write)finishWrite();
    quickDash.abort(); // mark failed/skip without hiding prior stage results
    for(unsigned i=0;i<QuickCount;++i)quickDrawLine(QuickStage(i));
    quickEvent(QuickStage::Report,QuickState::Running);
    recordSessionStages(); // report state is RUNNING, not a claimed disk receipt
    cart.timing.runMs=bus.clockMs()-autoStart;
    bool saved=report(false,mode==SessionMode::SuiteWrite||mode==SessionMode::SuiteRead);
    quickEvent(QuickStage::Report,saved?QuickState::Passed:QuickState::Failed);
    recordSessionStages(); // X details now include the actual receipt status
    topStatus();quickFinished();
    if(write)notifyWrite(sourceClosedOk()&&cart.programmed&&quickStagesOk()&&cart.readback.passed&&
                         (!isSuite(mode)||(clockOk&&cart.session.sdPassed)),saved);
    for(;;){
        unsigned k=getKey();if(k&(KEY_A|KEY_B))break;
        if(k&KEY_START){closeRequested=true;break;}
        if((k&KEY_Y)&&canRetryReport()){
            iprintf("\x1b[16;0H                                \x1b[16;0H%s",tr("Сохранение копии TXT...","Saving TXT copy..."));
            // No new cart commands or suite run; preserve the initial REPORT
            // stage and original operation outcome. Never retry an S guard.
            if(!report(false,false,true))playAlert(Alert::Error);
            quickDrawAll();quickFinished();
        }else if(k&KEY_X){rawReport();quickDrawAll();quickFinished();}
    }
}
static void suiteMenu(){
    if(sdCacheBypass)iprintf("%s",tr("\x1b[2JКомплексная проверка\nSD: без кэша DVM\n\nA: только чтение + SD\nY: сверить прошлую серию\n\nX: запись заблокирована\n\nB: назад",
        "\x1b[2JCombined verification\nSD: DVM cache off\n\nA: read only + SD\nY: recheck previous suite\n\nX: writes blocked\n\nB: back"));
    else iprintf("%s",tr("\x1b[2JКомплексная проверка\n\nA: только чтение + SD\n   ROM и SAVE не меняются\nY: сверить прошлую серию\n   После перезапуска, без записи\n\nX: тест + запись + SD\n   ROM/SAVE могут быть стёрты!\n   Только тестовый картридж\n   С резервными копиями\n   Затем L+A на файле\n\nB: назад",
        "\x1b[2JCombined verification\n\nA: read only + SD\n   ROM and SAVE unchanged\nY: recheck previous suite\n   After restart, read only\n\nX: test + write + SD\n   ROM/SAVE may be erased!\n   Test cart with backups only\n   Then L+A on file\n\nB: back"));
    for(;;){
        unsigned k=getKey();
        if(k&KEY_B)return;
        if(k&KEY_A){runSession(SessionMode::SuiteRead);return;}
        if(k&KEY_Y){runSession(SessionMode::Review);return;}
        if(k&KEY_X){
            if(!clockOk||fault||sdCacheBypass){playAlert(Alert::Error);iprintf("%s",tr("\nЗапись запрещена\n","\nWrites blocked\n"));waitKey();return;}
            runSession(SessionMode::SuiteWrite);return;
        }
    }
}
// In the experimental SD mode, allow only actions without active cartridge
// commands or writes. Keep the normal menu and all existing safety gates.
static bool availableWithSdMode(b2sui::Action action){
    using b2sui::Action;
    if(!sdCacheBypass)return true;
    switch(action){
    case Action::Analyze:case Action::Results:case Action::SaveReport:
    case Action::Readback:case Action::Diagnostics:case Action::StartGame:
    case Action::SdTest:case Action::Suite:return true;
    default:return false;
    }
}
static void menu(bool advanced,unsigned cursor){
    using namespace b2sui;
    topStatus();
    iprintf(tr("\x1b[2J%s\nROM %luK%s | SAVE %luK","\x1b[2J%s\nROM %luK%s | SAVE %luK"),
        advanced?tr("Диагностика картриджа","Cartridge diagnostics"):tr("Главное меню B2S v0.6.9","B2S v0.6.9 main menu"),
        (unsigned long)(cart.romLimit/KiB),cart.capacityUncertain?"?":"",(unsigned long)(cart.save.bytes/KiB));
    for(unsigned i=0;i<menuCount(advanced);++i){
        const auto& item=menuItem(advanced,i);
        iprintf("\x1b[%u;0H%c %s",i+3,i==cursor?'>':' ',tr(item.ru,item.en));
    }
    const auto& item=menuItem(advanced,cursor);
    const char* hint=tr(item.hintRu,item.hintEn);
    if(!availableWithSdMode(item.action))hint=tr("Недоступно без кэша DVM","Unavailable with DVM cache off");
    else if(sdCacheBypass&&item.action==Action::Suite)hint=tr("A/Y: чтение  X: запрещено","A/Y: read only  X: blocked");
    iprintf("\x1b[12;0H%s",hint);
    iprintf("\x1b[13;0H%s",sdCacheLabel());
    iprintf("\x1b[15;0H%s",tr("A: выбрать   ВВЕРХ/ВНИЗ","A: select   UP/DOWN"));
    iprintf("\x1b[16;0H%s",advanced?tr("B: главное меню","B: main menu"):tr("B: выход из программы","B: exit program"));
    iprintf("\x1b[17;0H%s",tr("SELECT: экран  Y: English","SELECT: screen  Y: Russian"));
    iprintf("\x1b[18;0H%s",fault?tr("СТОП: только отчёт","STOP: report only"):sdCacheBypass?tr("Запись ROM/SAVE запрещена","ROM/SAVE writes blocked"):!clockOk?tr("Таймер: запись запрещена","Clock: writes blocked"):tr("Не менять картридж на ходу","Never hot-swap cartridge"));
}
// Resolve while the working directory still identifies the report device.
// Never substitute a different default volume for a missing explicit one.
static std::string reportVolume(const std::string& cwd){
    const auto colon=cwd.find(':');
    const bool explicitName=colon!=std::string::npos;
    if(explicitName&&(colon==0||cwd.find_first_of("/\\")<colon))return {};
    const auto* device=GetDeviceOpTab(explicitName?cwd.c_str():"/");
    if(!device||!device->name||!*device->name)return {};
    std::string name=device->name;
    if(name.find_first_of(":/\\")!=std::string::npos||
       (explicitName&&cwd.substr(0,colon)!=name))return {};
    return name+":";
}
enum class SdExit {Detached,Unknown,StillMounted};
static bool exitReceiptAvailable(){
    return receipt.attempts&&!lastReport.empty()&&lastReport==receipt.name&&
           !receipt.error&&!strcmp(reportStage,"verified")&&!reportError;
}
static void showExitReceipt(){
    if(reportError){
        iprintf("\x1b[4;0H%s\n%.30s\nerrno %d",tr("TXT: СБОЙ","TXT: FAIL"),reportStage,reportError);
        showInitialReport(7);
        return;
    }
    if(!exitReceiptAvailable())return;
    iprintf("\x1b[4;0H%s\n%s\n%lu B  CRC %08lX",
            tr("TXT проверен до отключения","TXT checked before exit"),
            lastReport.c_str(),(unsigned long)receipt.bytes,(unsigned long)receipt.crc);
    showInitialReport(7);
}
static SdExit closeSd(const std::string& volume){
    SdExit result=SdExit::Unknown;
    if(sdReady&&!volume.empty()&&GetDeviceOpTab(volume.c_str())){
        iprintf("%s",tr("\x1b[2JЗавершение работы с SD...","\x1b[2JClosing SD volume..."));
        fatUnmount(volume.c_str());
        // The SDK returns void. Disappearance is not proof of media persistence.
        result=GetDeviceOpTab(volume.c_str())?SdExit::StillMounted:SdExit::Detached;
    }
    sdReady=false;
    if(result==SdExit::Detached)
        iprintf("%s",tr("\x1b[2JТом SD отключён.","\x1b[2JSD volume detached."));
    else if(result==SdExit::StillMounted)
        iprintf("%s",tr("\x1b[2JТом SD ещё подключён.\nНе извлекайте карту!","\x1b[2JSD volume still mounted.\nDo not remove the card!"));
    else
        iprintf("%s",tr("\x1b[2JТом SD не определён.\nОтключение пропущено.","\x1b[2JSD volume unknown.\nUnmount skipped."));
    iprintf("%s",tr("\nПроверьте TXT после перезапуска.","\nRecheck TXT after restart."));
    showExitReceipt();
    iprintf("\x1b[8;0H%s",sdCacheLabel());
    return result;
}
static void finishSd(const std::string& volume){
    const auto result=closeSd(volume);
    const bool reportShown=reportError||exitReceiptAvailable();
    const int frames=result==SdExit::Detached&&!reportShown?120:240;
    for(int i=0;i<frames&&pmMainLoop();++i)swiWaitForVBlank();
}
static void runMenuAndClose(const std::string& volume){
    using namespace b2sui;
    closeRequested=false;unsigned cur=0;bool advanced=false;menu(advanced,cur);
    while(pmMainLoop()){
        unsigned k=getKey();
        if(k&KEY_B){if(!advanced)break;advanced=false;cur=0;}
        else if(k&KEY_Y){toggleLanguage();}
        else if(k&KEY_UP)cur=moveCursor(advanced,cur,true);
        else if(k&KEY_DOWN)cur=moveCursor(advanced,cur,false);
        else if(k&KEY_A){
            Action action=menuItem(advanced,cur).action;
            if(!availableWithSdMode(action)){
                iprintf("%s",tr("\x1b[2JРежим SD без кэша.\nЗапись/тест заблокированы.","\x1b[2JDVM cache off mode.\nWrites/active tests blocked."));
                playAlert(Alert::Error);waitKey();
            }else if((!fault||allowedDuringFault(action))&&(clockOk||allowedDuringFault(action)||action==Action::Readback||action==Action::Analyze||action==Action::Diagnostics||action==Action::SdTest||action==Action::Suite)){
                // flash and runSession reset their own evidence after confirmation/selection.
                if(action==Action::Identify||
                   action==Action::NorAddresses||action==Action::NorFull||
                   action==Action::SaveSram||action==Action::SaveEeprom){cart.readback={};cart.timing={};cart.session={};}
                switch(action){
                case Action::SdTest:sdTest();break;
                case Action::Results:resultView();break;
                case Action::SaveReport:if(!saveReportCopy())playAlert(Alert::Error);resultView();break;
                case Action::Diagnostics:advanced=true;cur=0;break;
                case Action::Identify:scanNor();break;
                case Action::NorAddresses:activeNor(false);break;
                case Action::NorFull:activeNor(true);break;
                case Action::SaveAuto:activeSave(2);break;
                case Action::SaveSram:activeSave(0);break;
                case Action::SaveFlash:activeSave(1);break;
                case Action::SaveEeprom:activeEeprom();break;
                case Action::Analyze:pickRom();break;
                case Action::Readback:runSession(SessionMode::Compare);break;
                case Action::Suite:suiteMenu();break;
                case Action::ManualWrite:flash();break;
                case Action::QuickWrite:runSession(SessionMode::QuickWrite);break;
                case Action::StartGame:iprintf(tr("\x1b[2JВыключите DS.\nВключите и запустите GBA\nчерез системное меню.\nПрямой запуск пока отключён.\n","\x1b[2JPower off the DS.\nPower on and start GBA from\nthe system menu.\nDirect boot not supported.\n"));waitKey();break;
                }
            }
        }
        if(closeRequested)break;
        menu(advanced,cur);
    }
    gbacartClose();
    finishSd(volume);
}
#ifndef B2SE_TEST_HOST
int main(int argc,char** argv){
    (void)argc;(void)argv;initGraphics();soundEnable();startClock();scanKeys();sdReady=initSd(keysHeld()); // normal boot uses hardware-confirmed fatInitDefault
    if(!sdReady){iprintf(tr("Ошибка microSD / DLDI.\nПерезапустите с Slot-1.\n","microSD / DLDI error.\nRestart using Slot-1.\n"));iprintf("%s\n",sdCacheLabel());waitKey();return 1;}
    char cwd[1024];base=getcwd(cwd,sizeof(cwd))?cwd:"/";
    const auto volume=reportVolume(base);
    if(!gbacartOpen()){iprintf(tr("Slot-2 недоступен.\nНужна DS / DS Lite.\n","Slot-2 unavailable.\nUse DS / DS Lite.\n"));waitKey();finishSd(volume);return 1;}
    errno=0;FILE* profiles=fopen(path("B2SCART.TXT").c_str(),"rb");
    if(profiles){profileFileState=loadProfiles(profiles,extraProfiles)?"loaded":"invalid";fclose(profiles);}
    else if(errno!=ENOENT)profileFileState="read error";
    cart=inspect(bus,false);runMenuAndClose(volume);
    return 0;
}

#endif
