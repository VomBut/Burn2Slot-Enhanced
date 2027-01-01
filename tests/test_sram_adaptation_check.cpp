// SPDX-License-Identifier: GPL-3.0-or-later
// #251 standalone HOST; synthetic identities only, no ROM or SAVE files.
// g++ -std=c++17 -O2 -Wall -Wextra -Werror -Iarm9/include tests/test_sram_adaptation_check.cpp -o /tmp/b2s-sram-adaptation && /tmp/b2s-sram-adaptation
#include "sram_adaptation_check.h"
#include <cstdlib>
#include <iostream>
#include <limits>

namespace m=b2se::sram_adaptation_check;
using m::Payload;using m::Status;using m::EvidenceState;using m::SourceState;using m::Rtc;
constexpr uint32_t K=1024;
static size_t cases=0;
static m::Digest digest(uint8_t seed) {
    m::Digest d{};for(size_t i=0;i<d.size();++i)d[i]=uint8_t(seed+5*i);return d;
}
struct Fixture {
    m::Live l{{11,22,33},true};
    m::Game g;
    m::Target t;
    m::RecipeEvidence e;
    Fixture(Payload k=Payload::Eeprom,uint32_t n=512,
            Payload tk=Payload::Sram,uint32_t cap=32768) {
        g={l.scope,EvidenceState::Independent,SourceState::Original,Rtc::Absent,
           {digest(1),4*1024*1024,0x12345678,"synthetic-ROM-v1","synthetic-library-v1","logical-v1",k,n}};
        t={l.scope,EvidenceState::Independent,{tk,cap,cap,"synthetic-target-v1","target-layout-v1",cap==128*K,cap==128*K}};
        e={l.scope,EvidenceState::Independent,g.key,t.key,"synthetic-recipe-v1","transform-v1",
           1,true,true,m::Read|m::Write|m::Erase|m::Bank,true,g.key.sha256,g.key.sha256,
           {true,n,n,digest(42),digest(42)}};
    }
};
static void expect(const Fixture& f,Status want,const char* what,bool recipe=true) {
    ++cases;auto got=m::decide(f.l,f.g,f.t,recipe?&f.e:nullptr);
    if(got!=want){std::cerr<<"FAIL case "<<cases<<": "<<what<<", expected "<<int(want)<<", got "<<int(got)<<'\n';std::exit(1);}
}
template<class F> static void changed(const Fixture& f,Status want,const char* what,F fn) {
    auto a=f;fn(a);expect(a,want,what);
}
static void modelMatrix() {
    // Expected #108 cells independent of implementation. H denotes hypothetical
    // banked SRAM; native Flash 128 KiB still needs independent banks.
    const Payload games[]={Payload::Sram,Payload::Eeprom,Payload::Eeprom,Payload::Flash,Payload::Flash};
    const uint32_t sizes[]={32*K,512,8*K,64*K,128*K};
    const Payload targets[]={Payload::Sram,Payload::Sram,Payload::Sram,Payload::Sram,Payload::Sram,Payload::Sram,Payload::Eeprom,Payload::Eeprom,Payload::Flash,Payload::Flash};
    const uint32_t caps[]={256,512,8*K,32*K,64*K,128*K,512,8*K,64*K,128*K};
    using S=Status;
    const S matrix[5][10]={
        {S::CapacityRefused,S::CapacityRefused,S::CapacityRefused,S::NativeForReview,S::NativeForReview,S::NativeHypotheticalBankedForReview,S::CapacityRefused,S::CapacityRefused,S::RouteRefused,S::RouteRefused},
        {S::CapacityRefused,S::AdaptationForReview,S::AdaptationForReview,S::AdaptationForReview,S::AdaptationForReview,S::AdaptationHypotheticalBankedForReview,S::NativeForReview,S::RouteRefused,S::RouteRefused,S::RouteRefused},
        {S::CapacityRefused,S::CapacityRefused,S::AdaptationForReview,S::AdaptationForReview,S::AdaptationForReview,S::AdaptationHypotheticalBankedForReview,S::CapacityRefused,S::NativeForReview,S::RouteRefused,S::RouteRefused},
        {S::CapacityRefused,S::CapacityRefused,S::CapacityRefused,S::CapacityRefused,S::AdaptationForReview,S::AdaptationHypotheticalBankedForReview,S::CapacityRefused,S::CapacityRefused,S::NativeForReview,S::RouteRefused},
        {S::CapacityRefused,S::CapacityRefused,S::CapacityRefused,S::CapacityRefused,S::CapacityRefused,S::AdaptationHypotheticalBankedForReview,S::CapacityRefused,S::CapacityRefused,S::CapacityRefused,S::NativeForReview}};
    for(size_t i=0;i<5;++i)for(size_t j=0;j<10;++j) {
        Fixture f(games[i],sizes[i],targets[j],caps[j]);
        expect(f,matrix[i][j],"50-cell #108 matrix");
        if(matrix[i][j]==S::NativeForReview||matrix[i][j]==S::NativeHypotheticalBankedForReview) {
            expect(f,matrix[i][j],"native without recipe",false);
            changed(f,matrix[i][j],"native ignores library/recipe",[](auto& a){a.g.key.library.clear();a.e.matches=2;a.e.state=EvidenceState::Conflict;});
        }
    }
}
static void sourceAndScope() {
    Fixture f;
    expect(f,Status::AdaptationForReview,"exact candidate");
    changed(f,Status::Stale,"not current",[](auto& a){a.l.current=false;});
    for(auto member:{&m::Scope::session,&m::Scope::generation,&m::Scope::operation}) {
        changed(f,Status::Stale,"unknown current token",[&](auto& a){
            a.l.scope.*member=a.g.scope.*member=a.t.scope.*member=a.e.scope.*member=0;
        });
        changed(f,Status::Stale,"changed game token",[&](auto& a){++(a.g.scope.*member);});
        changed(f,Status::Stale,"changed target token",[&](auto& a){++(a.t.scope.*member);});
        changed(f,Status::Stale,"old recipe token",[&](auto& a){++(a.e.scope.*member);});
        changed(f,Status::Stale,"current scope changed",[&](auto& a){++(a.l.scope.*member);});
    }
    for(auto st:{EvidenceState::Unknown,EvidenceState::Conflict,static_cast<EvidenceState>(9)}) {
        changed(f,st==EvidenceState::Conflict?Status::ConflictingEvidence:Status::Unproven,"game evidence",[&](auto& a){a.g.state=st;});
        changed(f,st==EvidenceState::Conflict?Status::ConflictingEvidence:Status::TargetRefused,"target evidence",[&](auto& a){a.t.state=st;});
        changed(f,st==EvidenceState::Conflict?Status::ConflictingEvidence:Status::RecipeRefused,"recipe evidence",[&](auto& a){a.e.state=st;});
    }
    for(auto original:{SourceState::Unknown,SourceState::AlreadyAdapted,SourceState::Ambiguous,static_cast<SourceState>(9)})
        changed(f,Status::GameRefused,"unknown/repeated adaptation",[&](auto& a){a.g.original=original;});
    for(auto rtc:{Rtc::Unknown,Rtc::Present,static_cast<Rtc>(9)})
        changed(f,Status::GameRefused,"unsupported or unknown RTC",[&](auto& a){a.g.rtc=rtc;});
    changed(f,Status::GameRefused,"missing ROM digest",[](auto& a){a.g.key.sha256={};});
    for(uint32_t n:{0u,191u,33554433u,0xffffffffu})
        changed(f,Status::GameRefused,"invalid ROM bound",[&](auto& a){a.g.key.romBytes=n;});
    for(uint32_t n:{192u,33554432u})
        changed(f,Status::AdaptationForReview,"valid ROM bound",[&](auto& a){a.g.key.romBytes=a.e.source.romBytes=n;});
    Fixture none(Payload::None,0,Payload::Unknown,0);none.t.state=EvidenceState::Unknown;
    expect(none,Status::RomOnlyForReview,"new ROM only, NOT old save proof",false);
    changed(none,Status::GameRefused,"none has nonzero size",[](auto& a){a.g.key.size=1;});
    changed(none,Status::GameRefused,"none RTC",[](auto& a){a.g.rtc=Rtc::Present;});
}
static void shapesAndBanks() {
    for(auto k:{Payload::Unknown,Payload::None,static_cast<Payload>(99),Payload::Sram,Payload::Eeprom,Payload::Flash})
    for(uint32_t n:{0u,1u,255u,256u,257u,511u,512u,513u,1024u,2048u,4096u,8192u,16384u,32768u,65535u,65536u,65537u,131071u,131072u,131073u,0xffffffffu}) {
        Fixture f(k,n,Payload::Sram,128*K);
        const bool s=k==Payload::Sram&&(n==256||n==512||n==1024||n==2048||n==4096||n==8192||n==16384||n==32768||n==65536);
        const bool e=k==Payload::Eeprom&&(n==512||n==8192);
        const bool fl=k==Payload::Flash&&(n==65536||n==131072);
        expect(f,k==Payload::None&&n==0?Status::RomOnlyForReview:s?Status::NativeHypotheticalBankedForReview:
            e||fl?Status::AdaptationHypotheticalBankedForReview:Status::GameRefused,"source shape");
        Fixture t(Payload::Eeprom,512,k,n);
        const bool banked=n==128*K&&(k==Payload::Sram||k==Payload::Flash);
        auto want=(!s&&!e&&!fl&&!banked)?Status::TargetRefused:
            n<512?Status::CapacityRefused:k==Payload::Sram?(banked?Status::AdaptationHypotheticalBankedForReview:Status::AdaptationForReview):
            k==Payload::Eeprom&&n==512?Status::NativeForReview:Status::RouteRefused;
        expect(t,want,"target shape");
    }
    for(auto k:{Payload::Sram,Payload::Flash}) {
        Fixture f(Payload::Flash,128*K,k,128*K);
        expect(f,k==Payload::Sram?Status::AdaptationHypotheticalBankedForReview:Status::NativeForReview,"two proved banks");
        changed(f,Status::TargetRefused,"mirrored banks",[](auto& a){a.t.key.independentBanks=false;});
        changed(f,Status::TargetRefused,"no bank access proof",[](auto& a){a.t.key.bankAccessVerified=false;});
        for(uint32_t n:{0u,64*K,128*K+1,0xffffffffu})
            changed(f,Status::TargetRefused,"unaddressable physical capacity",[&](auto& a){a.t.key.addressed=n;});
    }
    Fixture f;
    changed(f,Status::TargetRefused,"flat partial addressability",[](auto& a){--a.t.key.addressed;});
    changed(f,Status::TargetRefused,"addressed exceeds physical",[](auto& a){++a.t.key.addressed;});
}
static void recipe() {
    for(auto k:{Payload::Eeprom,Payload::Flash})for(uint32_t n:{k==Payload::Eeprom?512u:64*K,k==Payload::Eeprom?8*K:128*K}) {
        Fixture f(k,n,Payload::Sram,128*K);
        expect(f,Status::AdaptationHypotheticalBankedForReview,"candidate on proved hypothetical SRAM");
        expect(f,Status::RecipeRefused,"no recipe",false);
        for(uint32_t count:{0u,2u,3u,0xffffffffu})
            changed(f,Status::LibraryRefused,"ambiguous or missing matches",[&](auto& a){a.e.matches=count;});
        changed(f,Status::LibraryRefused,"library unverified",[](auto& a){a.e.libraryVerified=false;});
        changed(f,Status::RecipeRefused,"provenance missing",[](auto& a){a.e.provenanceVerified=false;});
        for(uint32_t bit:{uint32_t(m::Read),uint32_t(m::Write),uint32_t(m::Erase),uint32_t(m::Bank)}) {
            const bool needed=bit==m::Read||bit==m::Write||(bit==m::Erase&&k==Payload::Flash)||(bit==m::Bank&&n==128*K);
            changed(f,needed?Status::ProceduresRefused:Status::AdaptationHypotheticalBankedForReview,"procedure coverage",[&](auto& a){a.e.procedures&=~bit;});
        }
        changed(f,Status::ProceduresRefused,"unknown procedure bit",[](auto& a){a.e.procedures|=0x80000000u;});
        changed(f,Status::AddressingRefused,"logical mapping",[](auto& a){a.e.addressingVerified=false;});
        changed(f,Status::SourceRefused,"source before differs",[](auto& a){a.e.sourceBefore[0]^=1;});
        changed(f,Status::SourceRefused,"source changed",[](auto& a){a.e.sourceAfter[31]^=1;});
        changed(f,Status::SourceRefused,"source proof self-consistent but wrong",[](auto& a){a.e.sourceBefore=a.e.sourceAfter=digest(7);});
        changed(f,Status::DataRefused,"no whole-byte roundtrip proof",[](auto& a){a.e.roundTrip.byteExact=false;});
        changed(f,Status::DataRefused,"truncated saved",[](auto& a){--a.e.roundTrip.savedBytes;});
        changed(f,Status::DataRefused,"appended restored",[](auto& a){++a.e.roundTrip.restoredBytes;});
        changed(f,Status::DataRefused,"both lengths truncated",[](auto& a){--a.e.roundTrip.savedBytes;--a.e.roundTrip.restoredBytes;});
        changed(f,Status::DataRefused,"missing roundtrip digest",[](auto& a){a.e.roundTrip.savedSha256=a.e.roundTrip.restoredSha256={};});
        for(size_t i=0;i<32;++i) {
            changed(f,Status::DataRefused,"changed restore digest",[&](auto& a){a.e.roundTrip.restoredSha256[i]^=1;});
            changed(f,Status::RecipeBindingMismatch,"different ROM same CRC/length",[&](auto& a){a.g.key.sha256[i]^=1;});
        }
        changed(f,Status::RecipeBindingMismatch,"changed ROM length",[](auto& a){++a.g.key.romBytes;});
        changed(f,Status::RecipeBindingMismatch,"changed ROM CRC",[](auto& a){a.e.source.romCrc^=1;});
        changed(f,Status::RecipeBindingMismatch,"changed ROM revision",[](auto& a){a.e.source.revision+="x";});
        changed(f,Status::RecipeBindingMismatch,"changed library exact id",[](auto& a){a.g.key.library+="x";});
        changed(f,Status::RecipeBindingMismatch,"changed source logical layout",[](auto& a){a.g.key.layout+="x";});
        changed(f,Status::RecipeBindingMismatch,"changed recipe source protocol",[](auto& a){a.e.source.kind=Payload::Unknown;});
        changed(f,Status::RecipeBindingMismatch,"changed recipe source size",[](auto& a){++a.e.source.size;});
        changed(f,Status::RecipeBindingMismatch,"changed target profile",[](auto& a){a.t.key.profile+="x";});
        changed(f,Status::RecipeBindingMismatch,"changed target layout",[](auto& a){a.t.key.layout+="x";});
        changed(f,Status::RecipeBindingMismatch,"recipe target protocol",[](auto& a){a.e.target.kind=Payload::Unknown;});
        changed(f,Status::RecipeBindingMismatch,"recipe capacity",[](auto& a){--a.e.target.capacity;});
        changed(f,Status::RecipeBindingMismatch,"recipe addressed",[](auto& a){--a.e.target.addressed;});
        changed(f,Status::RecipeBindingMismatch,"recipe independent banks",[](auto& a){a.e.target.independentBanks=false;});
        changed(f,Status::RecipeBindingMismatch,"recipe bank access",[](auto& a){a.e.target.bankAccessVerified=false;});
    }
    Fixture f;
    for(const auto& tag:{std::string(),std::string(" \n\r\t"),std::string("a\0b",3),std::string(65,'x')}) {
        changed(f,Status::GameRefused,"invalid revision",[&](auto& a){a.g.key.revision=tag;});
        changed(f,Status::GameRefused,"invalid source layout",[&](auto& a){a.g.key.layout=tag;});
        changed(f,Status::LibraryRefused,"invalid library",[&](auto& a){a.g.key.library=tag;});
        changed(f,Status::TargetRefused,"invalid profile",[&](auto& a){a.t.key.profile=tag;});
        changed(f,Status::TargetRefused,"invalid target layout",[&](auto& a){a.t.key.layout=tag;});
        changed(f,Status::RecipeRefused,"invalid recipe id",[&](auto& a){a.e.recipeId=tag;});
        changed(f,Status::RecipeRefused,"invalid transform",[&](auto& a){a.e.transformVersion=tag;});
    }
    changed(f,Status::AdaptationForReview,"64-byte exact tags",[](auto& a){
        a.g.key.revision=a.g.key.library=a.g.key.layout=std::string(64,'x');a.e.source=a.g.key;
        a.t.key.profile=a.t.key.layout=std::string(64,'y');a.e.target=a.t.key;
        a.e.recipeId=a.e.transformVersion=std::string(64,'z');
    });
}
int main() {
    modelMatrix();sourceAndScope();shapesAndBanks();recipe();
    std::cout<<"PASS: "<<cases<<" SRAM adaptation decision cases\n";
}
