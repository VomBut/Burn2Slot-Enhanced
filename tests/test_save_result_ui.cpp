// SPDX-License-Identifier: GPL-3.0-or-later
// M07-01b (#74): focused HOST result-screen composition, not a second
// transport/initialization test. Reuse the existing production renderer,
// framebuffer and I/O shims from test_session.cpp without running its main.
// Build with the same flags/wrappers as tests/run_session.sh, substituting
// this file for tests/test_session.cpp. Default strict exit 1 on any gap.
// --reproduce accepts exactly the documented REDs on master 610173d,
// for evidence collection only; it never calls a RED fixed.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wreturn-type" // renamed existing test main is never called
#define main b2s_existing_session_main
#include "test_session.cpp"
#undef main
#pragma GCC diagnostic pop

namespace {
enum class Scenario { Healthy, SaveFail, SaveCancel, SaveFailB, None,
                      TxtFail, SaveFailTxt, RomFail };
const char* name(Scenario c){
    switch(c){
        case Scenario::Healthy:return "healthy";
        case Scenario::SaveFail:return "SAVE FAIL";
        case Scenario::SaveCancel:return "SAVE B";
        case Scenario::SaveFailB:return "SAVE FAIL+B";
        case Scenario::None:return "None/0";
        case Scenario::TxtFail:return "TXT FAIL";
        case Scenario::SaveFailTxt:return "SAVE FAIL+TXT FAIL";
        case Scenario::RomFail:return "ROM FAIL";
    }
    return "?";
}
bool saveError(Scenario c){
    return c==Scenario::SaveFail||c==Scenario::SaveFailB||c==Scenario::SaveFailTxt;
}
bool stopped(Scenario c){return c==Scenario::SaveCancel||c==Scenario::SaveFailB;}
bool txtError(Scenario c){return c==Scenario::TxtFail||c==Scenario::SaveFailTxt;}
bool romOk(Scenario c){return c!=Scenario::RomFail;}
bool operationOk(Scenario c){return romOk(c)&&!saveError(c)&&!stopped(c);}
bool isNoSave(Scenario c){return c==Scenario::None;}

// Stage states mirror already covered QA-06/07/08 and M05-02 traces:
// manual EEPROM may cancel mid-init; Quick SRAM completes its protocol
// before acknowledging B (INIT PASS + stop, subsequent readback SKIP).
void fixture(Scenario c,bool manual,SessionMode mode){
    cart={};selected={};writeStop={};receipt={};hasRom=true;
    reportError=0;reportStage="verified";lastReport="B6030001.TXT";
    receipt.name=lastReport;receipt.bytes=512;receipt.crc=0x12345678;
    sdReady=clockOk=true;sdCacheBypass=false;fault=false;writing=false;
    runMode=mode;sdGateRunning=false;
    cart.session.mode=manual?"manual_write":sessionName(mode);
    cart.session.sourceCloseAttempted=true;
    cart.session.initialReport=txtError(c)?"FAIL":"PASS";
    if(txtError(c)){
        reportError=EIO;reportStage="write";lastReport.clear();
        receipt={};receipt.error=EIO;receipt.stage=reportStage;
    }
    selected.ok=selected.headerOk=true;selected.bytes=32769;selected.crc=0x88776655;
    memcpy(selected.title,"SYNTH TEST",11);
    selected.save=isNoSave(c)?SaveInfo{SaveType::None,0}:
        SaveInfo{manual&&c==Scenario::SaveCancel?SaveType::Eeprom4K:SaveType::Sram,
                 manual&&c==Scenario::SaveCancel?512u:32*KiB};
    selected.exactDb=isNoSave(c)||(manual&&c==Scenario::SaveCancel);
    assert(explicitNoSave(selected)==isNoSave(c));
    cart.romLimit=8*MiB;cart.romTest.attempted=true;cart.romTest.passed=operationOk(c);
    if(!isNoSave(c)){
        cart.save=selected.save;cart.save.tested=true;
        cart.saveTest.attempted=cart.saveTest.passed=true;
    }
    cart.programmed=operationOk(c);cart.writeTrace.mode="word";
    if(stopped(c)){writeStop.requested=true;writeStop.stopped=true;}
    auto& init=cart.session.saveInit;
    init.attempted=romOk(c)&&!isNoSave(c);
    init.cancelled=manual&&c==Scenario::SaveCancel;
    init.passed=init.attempted&&!saveError(c)&&!init.cancelled;
    init.stopRequested=stopped(c);
    cart.operation=saveError(c)?"SAVE init failed":stopped(c)?
        "cancelled by B; ROM/SAVE may be incomplete":romOk(c)?"verified (word)":"final ROM verify mismatch";
    if(manual){
        cart.session.manualRomResult=romOk(c)?"PASS":"FAIL";
        cart.session.manualResult=operationOk(c)?"PASS":saveError(c)||!romOk(c)?"FAIL":"CANCELLED";
        cart.session.manualStop=stopped(c);
    }else{
        quickDash.prepare(mode);
        for(unsigned i=0;i<unsigned(QuickStage::Count);++i)
            quickDash.mark(QuickStage(i),QuickState::Passed);
        if(isNoSave(c)){
            quickDash.mark(QuickStage::Save,QuickState::Skipped);
            quickDash.mark(QuickStage::Init,QuickState::Skipped);
        }else if(saveError(c)){
            quickDash.mark(QuickStage::Init,QuickState::Failed);
        }else if(!romOk(c)){
            quickDash.mark(QuickStage::Verify,QuickState::Failed);
            quickDash.mark(QuickStage::Init,QuickState::Skipped);
        }
        if(operationOk(c)){
            cart.readback.attempted=cart.readback.complete=cart.readback.passed=true;
            cart.readback.expectedBytes=cart.readback.checkedBytes=selected.bytes;
            cart.readback.expectedCrc=cart.readback.cartCrc=cart.readback.fileCrc=selected.crc;
        }else quickDash.mark(QuickStage::Readback,QuickState::Skipped);
        if(txtError(c))quickDash.mark(QuickStage::Report,QuickState::Failed);
        if(isSuite(mode)){
            cart.session.sdAttempted=cart.session.sdPassed=true;
            cart.session.sdCreated=cart.session.sdVerified=10;
        }
        recordSessionStages();
    }
}
std::string rendered(const char* text){
    auto s=screenLine(text);
    while(!s.empty()&&s.back()==' ')s.pop_back();
    return s;
}
bool hasText(const char* text){
    auto wanted=rendered(text);
    for(unsigned y=0;y<b2sui::Rows;++y)
        if(row(y).find(wanted)!=std::string::npos)return true;
    return false;
}
bool begins(unsigned y,const char* text){return row(y).find(rendered(text))==0;}
bool status(unsigned y,const char* text){return row(y).substr(26).find(rendered(text))==0;}
bool phaseVerified(){
    // Accept an affirmative ROM phase label, separate from the SAVE/error
    // result. Do not count ROM TEST, the report, or a generic error as VERIFY.
    return hasText(tr("Запись ROM: OK","ROM written: OK"))||
           hasText(tr("Контроль ROM: OK","ROM VERIFY: OK"))||
           hasText("ROM VERIFY: PASS")||hasText(tr("Контроль ROM: PASS","ROM verified: OK"));
}
bool noSaveLabel(){
    return hasText(tr("SAVE: игре не нужен","SAVE not required by game"))||
           hasText(tr("SAVE не нужен","SAVE not required"));
}
bool reportField(const std::string& body,const char* key){
    return body.find(std::string(key)+"\n")!=std::string::npos;
}
unsigned checks=0,red=0,unexpected=0;
void check(bool pass,bool knownRed,const char* group,Scenario c,const char* what){
    ++checks;
    if(pass)printf("PASS %s %s %s: %s\n",ru?"RU":"EN",group,name(c),what);
    else if(knownRed){++red;printf("RED  %s %s %s: %s\n",ru?"RU":"EN",group,name(c),what);}
    else {++unexpected;printf("UNEXPECTED %s %s %s: %s\n",ru?"RU":"EN",group,name(c),what);}
}
void readOnlyRender(bool manual){
    unsigned nr=bus.romWrites,sw=bus.saveWrites,e=bus.erasures,p=bus.programs,
             b=bus.bufferCount,sr=bus.allSaveReads,cues=alerts;
    if(manual)details();
    else {quickDrawAll();quickFinished();}
    assert(bus.romWrites==nr&&bus.saveWrites==sw&&bus.erasures==e&&
           bus.programs==p&&bus.bufferCount==b&&bus.allSaveReads==sr&&alerts==cues);
}
void quickCase(Scenario c,SessionMode mode){
    const char* group=mode==SessionMode::SuiteWrite?"suite":"quick";
    fixture(c,false,mode);readOnlyRender(false);
    const auto body=currentReport();
    check(begins(8,tr("Контроль ROM","Verify ROM"))&&
          status(8,romOk(c)?"OK":tr("СБОЙ","FAIL")),false,group,c,"independent VERIFY row");
    const char* initState=saveError(c)?tr("СБОЙ","FAIL"):
        (!romOk(c)||isNoSave(c))?tr("ПРОП","SKIP"):"OK";
    check(begins(9,tr("Очистка SAVE","Init SAVE"))&&status(9,initState),false,group,c,"independent SAVE INIT row");
    check(hasText(tr("Все этапы выполнены","All stages passed"))==(operationOk(c)&&!txtError(c)),
          false,group,c,"no misleading overall success");
    if(saveError(c))check(begins(12,tr("Ошибка очистки SAVE","SAVE init error")),false,group,c,"explicit SAVE error");
    if(stopped(c))check(begins(13,saveError(c)?tr("Ошибка SAVE; нажата B","SAVE failed; B pressed"):
                                     tr("Остановлено кнопкой B","Stopped by B")),false,group,c,"B/real-error message");
    if(isNoSave(c))check(noSaveLabel(),false,group,c,"explicit game None/0");
    if(txtError(c))check(status(11,tr("СБОЙ","FAIL"))&&begins(16,"SD: write (5)")&&
        hasText(tr("TXT: СБОЙ","TXT: FAIL")),false,group,c,"TXT result separate from ROM/SAVE");
    check(reportField(body,romOk(c)?"SESSION_VERIFY=PASS":"SESSION_VERIFY=FAIL")&&
        reportField(body,saveError(c)?"SAVE_INIT_result=FAIL":
          !romOk(c)||isNoSave(c)?"SAVE_INIT_result=SKIP":"SAVE_INIT_result=PASS")&&
        reportField(body,operationOk(c)?"ROM_program_verified=1":"ROM_program_verified=0")&&
        reportField(body,operationOk(c)?"SESSION_checks=PASS":"SESSION_checks=FAIL"),
        false,group,c,"report retains phase evidence, not false success");
}
void manualCase(Scenario c){
    fixture(c,true,SessionMode::QuickWrite);readOnlyRender(true);
    const auto body=currentReport();
    // The manual detail screen currently prints cart.programmed, which is
    // aggregate success and was revoked on SAVE failure or cancellation.
    // The earlier MANUAL_ROM_result=PASS is still in the actual report.
    if(romOk(c)&&!operationOk(c))
        check(phaseVerified(),true,"manual",c,"display successful ROM VERIFY separately");
    else
        check(phaseVerified()==romOk(c),false,"manual",c,"ROM result");
    if(saveError(c))check(begins(15,tr("Ошибка очистки SAVE","SAVE init error")),false,"manual",c,"explicit SAVE error");
    else if(stopped(c))check(begins(15,tr("Отмена! Проверьте ROM и SAVE","Stopped! Check ROM and SAVE")),
                                false,"manual",c,"cancel message");
    else if(!romOk(c))check(begins(15,tr("Ошибка записи ROM","ROM programming error")),false,"manual",c,"ROM refusal message");
    if(isNoSave(c))check(noSaveLabel(),true,"manual",c,"explicit game None/0, not unknown or failed SAVE");
    if(txtError(c))check(hasText("SD: write (5)")&&
        begins(18,tr("Первый TXT: СБОЙ","First TXT: FAIL")),false,"manual",c,"TXT result remains separate");
    check(reportField(body,romOk(c)?"MANUAL_ROM_result=PASS":"MANUAL_ROM_result=FAIL")&&
        reportField(body,operationOk(c)?"MANUAL_result=PASS":saveError(c)||!romOk(c)?"MANUAL_result=FAIL":"MANUAL_result=CANCELLED")&&
        reportField(body,saveError(c)?"SAVE_INIT_result=FAIL":c==Scenario::SaveCancel?"SAVE_INIT_result=CANCELLED":
                            isNoSave(c)||!romOk(c)?"SAVE_INIT_result=SKIP":"SAVE_INIT_result=PASS")&&
        reportField(body,operationOk(c)?"ROM_program_verified=1":"ROM_program_verified=0"),
        false,"manual",c,"report retains ROM/SAVE/aggregate evidence");
}
} // namespace

int main(int argc,char** argv){
    const bool reproduce=argc==2&&!strcmp(argv[1],"--reproduce");
    if(argc>1&&!reproduce)return 2;
    constexpr Scenario scenarios[]={Scenario::Healthy,Scenario::SaveFail,
        Scenario::SaveCancel,Scenario::SaveFailB,Scenario::None,
        Scenario::TxtFail,Scenario::SaveFailTxt,Scenario::RomFail};
    for(bool russian:{false,true}){
        ru=russian;
        for(auto c:scenarios){
            quickCase(c,SessionMode::QuickWrite);
            quickCase(c,SessionMode::SuiteWrite);
            manualCase(c);
        }
    }
    printf("M07-01b: %u checks, %u PASS, %u RED, %u UNEXPECTED\n",
           checks,checks-red-unexpected,red,unexpected);
    if(unexpected)return 1;
    if(reproduce){
        const unsigned baselineRed=10; // 4 partial-ROM states + None/0, RU/EN
        if(red==baselineRed){puts("REPRODUCED, NOT FIXED");return 0;}
        puts("RED set changed: inspect, use strict mode for acceptance");return 1;
    }
    return red?1:0;
}
