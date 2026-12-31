// SPDX-License-Identifier: GPL-3.0-or-later
// #96: Pure reconciliation, no device or file IO. Compare #82's 40 native
// pairs and the #89/#90-95 normalized transcript boundaries.
#include "save_detect.h"
#include <cstdlib>
#include <iostream>
using namespace b2se::save_detect;
static unsigned checks = 0;
static void check(bool pass, const char* label) {
    ++checks;
    if (!pass) { std::cerr << "FAIL " << label << " #" << checks << '\n'; std::exit(1); }
}
static Evidence base() {
    Evidence e;
    e.session = 11; e.stable = true; e.nor = {11,true,16*1024*KiB,16*1024*KiB};
    e.backup = {11,true};
    return e;
}
static Profile profile(Kind kind, uint32_t size) {
    return {State::Verified,11,true,1,true,kind,size};
}
static Evidence board(Kind kind, uint32_t size, Source source, uint16_t id=0) {
    auto e = base(); e.profile = profile(kind,size);
    e.family = {State::Verified,11, kind == Kind::SramFram ? Family::SramFram :
                kind == Kind::Flash ? Family::Flash : Family::Eeprom};
    e.reports[0] = {State::Verified,11,source,size,id};
    if (kind == Kind::Eeprom) e.eepromSelection = {11,size};
    return e;
}
static Game game(GameKind kind, uint32_t bytes) {
    return {11,kind,bytes,1024*KiB,GameSource::DatabaseCrcLength,true,false};
}
static void absentSize(const Evidence& e, const char* label) {
    auto d = detect(e);
    check(d.kind==Kind::Unknown && !d.bytes && d.source==Source::None &&
          d.confidence==Confidence::Unknown && d.flashId==0,label);
}
static void routes() {
    auto none=base(); none.profile=profile(Kind::Absent,0);
    std::array<Evidence,8> boards{{
        board(Kind::SramFram,32*KiB,Source::SramWindow),
        board(Kind::SramFram,64*KiB,Source::SramWindow),
        board(Kind::Flash,64*KiB,Source::Flash64Window,0xbfd4),
        board(Kind::Flash,128*KiB,Source::Flash128Windows,0x6213),
        board(Kind::Eeprom,512,Source::EepromWindow),
        board(Kind::Eeprom,8192,Source::EepromWindow),base(),none
    }};
    const std::array<Game,5> games{{game(GameKind::Sram,32*KiB),game(GameKind::Flash,64*KiB),
        game(GameKind::Flash,128*KiB),game(GameKind::Eeprom,512),game(GameKind::Eeprom,8192)}};
    const std::array<unsigned,5> native{{3,4,8,16,32}};
    for (unsigned i=0;i<games.size();++i) for(unsigned j=0;j<boards.size();++j) {
        auto g=games[i]; auto e=boards[j];
        check((choose(g,e).route==Route::NativeReview)==bool(native[i]&(1u<<j)),"#82 native matrix");
        check(choose(g,e,Mode::Back).route==Route::Cancelled,"cancel");
        check(choose(g,e,static_cast<Mode>(99)).route==Route::ModeInvalid,"invalid mode");
        check(choose(g,e,Mode::Batteryless).route!=Route::BatterylessReview,"no layout");
        check((choose(g,e,Mode::Batteryless,{11,true}).route==Route::BatterylessReview)
              ==(i==0&&j<2),"explicit batteryless matrix");
        check(choose(g,e,Mode::Batteryless,{10,true}).route!=Route::BatterylessReview,"stale layout");
        auto changed=g; changed.rtc=true;
        check(choose(changed,e).route==Route::GameUnknown,"RTC");
        changed=g; changed.certain=false;
        check(choose(changed,e).route==Route::GameUnknown,"uncertain game");
        changed=g; changed.session=12;
        check(choose(changed,e).route==Route::GameUnknown,"stale game");
        for(auto length:{uint64_t(0),uint64_t(e.nor.windowBytes)+1,UINT64_C(0x100000001)}) {
            changed=g; changed.romBytes=length;
            check(choose(changed,e).route==Route::NorBlocked,"fit");
        }
        auto invalid=e; invalid.nor.session=12;
        check(choose(g,invalid).route==Route::NorBlocked,"stale geometry");
        invalid=e; invalid.nor.verified=false;
        check(choose(g,invalid).route==Route::NorBlocked,"unverified NOR");
        invalid=e; invalid.stable=false;
        check(choose(g,invalid).route==Route::NorBlocked,"unstable contact");
        invalid=e; invalid.cancelled=true;
        check(choose(g,invalid).route==Route::Cancelled,"operation cancelled");
    }
    for (auto e:boards) for (Mode mode:{Mode::Ordinary,Mode::Batteryless}) {
        auto g=game(GameKind::None,0);
        check(choose(g,e,mode).route==Route::RomOnlyReview,"None distinct from physical absence");
        g.source=GameSource::Marker;
        check(choose(g,e,mode).route==Route::GameUnknown,"None marker not exact");
        g=game(GameKind::None,1);
        check(choose(g,e,mode).route==Route::GameUnknown,"None nonzero");
        g=game(GameKind::Unknown,0);
        check(choose(g,e,mode).route==Route::GameUnknown,"Unknown not None");
        g=game(GameKind::Eeprom,512);g.source=GameSource::Marker;
        check(choose(g,e,mode).route==Route::GameUnknown,"EEPROM marker not size");
        auto big=e;big.nor.physicalBytes=MaxRom;
        check(choose(game(GameKind::None,0),big,mode).route==Route::WindowBlocked,"physical 32MiB None veto");
    }
    for(unsigned i=0;i<games.size();++i) {
        auto g=games[i];g.source=GameSource::Marker;
        const unsigned j=i==0?0:i+1;
        check(choose(g,boards[j]).route==(i<3?Route::NativeReview:Route::GameUnknown),"marker provenance");
    }
    auto small=board(Kind::SramFram,16*KiB,Source::SramWindow);
    check(choose(games[0],small).route==Route::CapacityBlocked,"capacity before route");
    auto profileOnly=boards[0];profileOnly.reports[0]={};profileOnly.family={};
    check(choose(games[0],profileOnly).route==Route::NeedProtocolEvidence,"profile not native");
    auto e=boards[0];e.nor.physicalBytes=MaxRom;e.nor.windowBytes=MaxRom;
    auto g=games[0];g.romBytes=MaxRom;
    check(choose(g,e).route==Route::NativeReview,"32MiB SRAM route");
}
static void detection() {
    auto e=base();
    absentSize(e,"no passive evidence");
    e.profile=profile(Kind::Absent,0);
    auto d=detect(e);
    check(d.kind==Kind::Absent && d.bytes==0 && d.confidence==Confidence::ProfileConfirmed,"exact absence");
    e.profile.matches=2;absentSize(e,"ambiguous profile");
    e.profile=profile(Kind::Absent,0);e.profile.independent=false;absentSize(e,"NOR-only profile");
    e.profile=profile(Kind::Absent,0);e.profile.norMatches=false;absentSize(e,"NOR contradiction");
    e.profile=profile(Kind::Absent,0);e.profile.session=10;absentSize(e,"stale absence");
    e.profile=profile(Kind::Absent,1);absentSize(e,"invalid absence");

    for(uint32_t size=256;size<=64*KiB;size*=2) {
        auto a=board(Kind::SramFram,size,Source::SramWindow);
        check(detect(a).bytes==size && detect(a).confidence==Confidence::TestConfirmed,"SRAM mapped sizes");
        a.profile={};
        check(detect(a).bytes==size,"independent SRAM family");
        a.family.family=Family::Parallel8;absentSize(a,"parallel family alone not SRAM");
    }
    auto invalid=board(Kind::SramFram,32*KiB,Source::SramWindow);
    invalid.reports[0].bytes=16*KiB;absentSize(invalid,"profile vs mapped size");
    invalid=board(Kind::SramFram,32*KiB,Source::SramWindow);
    invalid.reports[0].flashId=0xbfd4;absentSize(invalid,"SRAM cannot have Flash ID");
    invalid=board(Kind::SramFram,32*KiB,Source::SramWindow);
    invalid.family.family=Family::Flash;absentSize(invalid,"family vs profile");
    invalid.profile={};absentSize(invalid,"family vs active");
    const std::array<uint16_t,5> ids{{0xbfd4,0xc21c,0x321b,0xc209,0x6213}};
    for(unsigned i=0;i<ids.size();++i) {
        auto size=i<3?64*KiB:128*KiB;
        auto s=i<3?Source::Flash64Window:Source::Flash128Windows;
        auto a=board(Kind::Flash,size,s,ids[i]);
        check(detect(a).bytes==size && detect(a).flashId==ids[i],"supported ID");
        auto wrong=a;wrong.reports[0].bytes=192*KiB-size;absentSize(wrong,"wrong ID size");
        for(uint16_t id:{uint16_t(0),uint16_t(0xffff),uint16_t(0x1234)}) {
            wrong=a;wrong.reports[0].flashId=id;absentSize(wrong,"unknown ID not SRAM");
        }
        if(i>=3) {
            auto nominal=a;nominal.reports[0].source=Source::Flash64Id;
            absentSize(nominal,"128KiB cannot use nominal 64KiB proof");
        }
        if(i<3) {
            auto nominal=a;nominal.reports[0].source=Source::Flash64Id;
            check(detect(nominal).confidence==Confidence::IdConfirmed,"nominal ID confidence");
            check(choose(game(GameKind::Flash,size),nominal).route==Route::NeedProtocolEvidence,"ID not full test");
            nominal.reports[1]=a.reports[0];
            check(detect(nominal).confidence==Confidence::TestConfirmed,"full proof upgrades ID");
            std::swap(nominal.reports[0],nominal.reports[1]);
            check(detect(nominal).confidence==Confidence::TestConfirmed,"order independence");
            nominal.reports[0].flashId=ids[(i+1)%3];absentSize(nominal,"conflicting equal-size ID");
        }
    }
    for(uint32_t size:{512u,8192u}) {
        auto a=board(Kind::Eeprom,size,Source::EepromWindow);
        check(detect(a).bytes==size,"EEPROM full proof");
        auto bad=a;bad.profile={};absentSize(bad,"EEPROM exact size independent");
        bad=a;bad.eepromSelection.bytes=size==512?8192:512;absentSize(bad,"EEPROM selection conflict");
        bad=a;bad.eepromSelection.session=10;absentSize(bad,"stale selection");
        bad=a;bad.nor.physicalBytes=MaxRom;absentSize(bad,"EEPROM physical 32MiB veto");
        bad=a;bad.nor.windowBytes=MaxRom;absentSize(bad,"invalid mapped window");
        bad=a;bad.nor.verified=false;absentSize(bad,"EEPROM geometry");
        bad=a;bad.nor.session=10;absentSize(bad,"stale EEPROM geometry");
    }
    for(auto a:{board(Kind::SramFram,32*KiB,Source::SramWindow),
                board(Kind::Flash,64*KiB,Source::Flash64Window,0xbfd4),
                board(Kind::Flash,128*KiB,Source::Flash128Windows,0xc209),
                board(Kind::Eeprom,512,Source::EepromWindow),
                board(Kind::Eeprom,8192,Source::EepromWindow)}) {
        auto b=a;b.reports[0]={};auto p=detect(b);
        check(p.confidence==Confidence::ProfileConfirmed,"profile not tested");
        b=a;b.reports[0].state=State::Rejected;absentSize(b,"failed test revokes profile");
        b=a;b.reports[0].session=10;absentSize(b,"stale test");
        b=a;b.backup.verified=false;absentSize(b,"no backup receipt");
        b=a;b.backup.session=10;absentSize(b,"stale backup receipt");
        b=a;b.profile.session=10;absentSize(b,"stale profile");
        b=a;b.family.session=10;absentSize(b,"stale family");
        b=a;b.session=0;absentSize(b,"zero token");
        b=a;b.session=12;absentSize(b,"cart/ROM operation changed");
        b=a;b.stable=false;absentSize(b,"unstable reads");
        b=a;b.cancelled=true;absentSize(b,"cancelled report");
        b=a;b.conflict=true;absentSize(b,"conflicting evidence");
        b=a;b.profile=profile(Kind::Absent,0);absentSize(b,"absent vs presence");
        b.family={};
        check(detect(b).reason==Reason::Conflict,"explicit absence contradicts independent positive report");
        b=a;b.reports[1]={State::Rejected,11,Source::Flash64Id,64*KiB,0};absentSize(b,"later failing report");
        b=a;b.reports[0].source=Source::BoardRevision;absentSize(b,"profile cannot pretend to be active");
    }
    auto both=base();both.family={State::Verified,11,Family::Parallel8};
    both.reports[0]={State::Verified,11,Source::Flash64Id,64*KiB,0xbfd4};
    both.reports[1]={State::Verified,11,Source::Flash128Windows,128*KiB,0xc209};
    absentSize(both,"contradicting reports without exact profile");
    std::swap(both.reports[0],both.reports[1]);absentSize(both,"conflict order independent");
}
int main() {
    routes(); detection();
    std::cout<<"PASS #96: "<<checks<<" assertions; 40 native pairs; normalized evidence only; no write authorization\n";
}
