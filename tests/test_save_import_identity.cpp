// SPDX-License-Identifier: GPL-3.0-or-later
// #249 standalone HOST; synthetic identities and digests, no ROM/SAVE files.
// g++ -std=c++17 -O2 -Wall -Wextra -Werror -Iarm9/include tests/test_save_import_identity.cpp -o /tmp/b2s-import-id && /tmp/b2s-import-id
#include "save_import_identity.h"
#include <cstdlib>
#include <iostream>
#include <limits>
#include <utility>

namespace m=b2se::save_import_identity;
using m::Encoding; using m::EvidenceState; using m::Status;
using m::Medium; using m::Payload;
static size_t cases=0;
static void check(bool ok,const char* what) {
    if(!ok) { std::cerr<<"FAIL case "<<cases<<": "<<what<<'\n'; std::exit(1); }
}
static m::Digest digest(uint8_t seed) {
    m::Digest d{};for(size_t i=0;i<d.size();++i)d[i]=uint8_t(seed+3*i);return d;
}
struct Fixture {
    m::Provenance p;
    m::Snapshot s;
    m::Target t;
    explicit Fixture(Encoding e=Encoding::B2sv1,Medium medium=Medium::Separate,
                     Payload kind=Payload::Sram,uint32_t bytes=32768) {
        p.state=EvidenceState::Independent;p.encoding=e;
        p.identity={0x12345678u,4u*1024*1024,medium,kind,bytes,"synthetic-P1","linear-v1"};
        p.romSha256=digest(10);p.fileSha256=digest(42);p.payloadCrc=0x87654321u;
        p.fileBytes=bytes+(e==Encoding::B2sv1?192u:0u);
        s.encoding=e;s.complete=true;s.fileBytes=p.fileBytes;s.payloadBytes=bytes;
        s.payloadCrc=p.payloadCrc;s.fileSha256=p.fileSha256;
        if(e==Encoding::B2sv1) {
            p.capture=m::Capture{7,2,9};s.recorded=m::Metadata{p.identity,*p.capture};
        }
        // Independent receiver on another DS: no historical tokens transferred.
        t={EvidenceState::Independent,p.identity,p.romSha256};
    }
};
static void expect(const Fixture& f,Status expected,const char* what) {
    ++cases;const auto got=m::match(f.s,f.p,f.t);
    if(got!=expected) {
        std::cerr<<"expected "<<int(expected)<<", got "<<int(got)<<'\n';
        check(false,what);
    }
}
template<class F> static void changed(const Fixture& f,Status expected,const char* why,F change) {
    auto a=f;change(a);expect(a,expected,why);
}
static void evidence() {
    for(auto e:{Encoding::RawGame,Encoding::RawPhysical,Encoding::B2sv1}) {
        Fixture f(e);expect(f,Status::IdentifiedForReview,"exact transfer");
        changed(f,Status::UnknownFormat,"unknown observed format",[](auto& a){a.s.encoding=Encoding::Unknown;});
        changed(f,Status::UnknownFormat,"invalid source enum",[](auto& a){a.p.encoding=static_cast<Encoding>(127);});
        changed(f,Status::UnknownFormat,"invalid snapshot enum",[](auto& a){a.s.encoding=static_cast<Encoding>(127);});
        for(auto other:{Encoding::RawGame,Encoding::RawPhysical,Encoding::B2sv1}) if(e!=other)
            changed(f,Status::FormatMismatch,"no format fallback",[&](auto& a){a.s.encoding=other;});
        changed(f,Status::IncompleteSnapshot,"read close/EOF not confirmed",[](auto& a){a.s.complete=false;});
        for(auto state:{EvidenceState::Unknown,EvidenceState::Conflict,static_cast<EvidenceState>(77)}) {
            auto expected=state==EvidenceState::Conflict?Status::ConflictingEvidence:Status::Unproven;
            changed(f,expected,"source provenance",[&](auto& a){a.p.state=state;});
            changed(f,expected,"receiver provenance",[&](auto& a){a.t.state=state;});
        }
        changed(f,Status::Unproven,"matching file self-described only",[](auto& a){a.p.state=EvidenceState::Unknown;});
        changed(f,Status::Unproven,"missing source ROM digest",[](auto& a){a.p.romSha256={};});
        changed(f,Status::Unproven,"missing target ROM digest",[](auto& a){a.t.romSha256={};});
        changed(f,Status::Unproven,"missing journal file digest",[](auto& a){a.p.fileSha256={};});
        changed(f,Status::Unproven,"missing snapshot file digest",[](auto& a){a.s.fileSha256={};});
        for(size_t i=0;i<32;++i) {
            changed(f,Status::RomMismatch,"foreign ROM with SAME CRC and length",[&](auto& a){a.t.romSha256[i]^=0xff;});
            changed(f,Status::FileMismatch,"changed file with SAME CRC and length",[&](auto& a){a.s.fileSha256[i]^=0xff;});
        }
        changed(f,Status::RomMismatch,"ROM CRC",[](auto& a){a.t.identity.romCrc^=1;});
        changed(f,Status::RomMismatch,"ROM length",[](auto& a){++a.t.identity.romBytes;});
        changed(f,Status::MediumMismatch,"medium",[](auto& a){a.t.identity.medium=Medium::BatterylessNor;});
        changed(f,Status::ProtocolMismatch,"same size different protocol",[](auto& a){
            a.p.identity.bytes=65536;a.t.identity=a.p.identity;a.t.identity.payload=Payload::Flash;
        });
        changed(f,Status::SizeMismatch,"logical size",[](auto& a){a.t.identity.bytes*=2;});
        changed(f,Status::ProfileMismatch,"profile exact",[](auto& a){a.t.identity.profile+=" ";});
        changed(f,Status::LayoutMismatch,"layout exact",[](auto& a){a.t.identity.layout="linear-v2";});
        changed(f,Status::LengthMismatch,"short export",[](auto& a){--a.p.fileBytes;});
        changed(f,Status::LengthMismatch,"trailing byte",[](auto& a){++a.s.fileBytes;});
        changed(f,Status::LengthMismatch,"payload short",[](auto& a){--a.s.payloadBytes;});
        changed(f,Status::LengthMismatch,"overflow length",[](auto& a){a.s.fileBytes=std::numeric_limits<uint64_t>::max();});
        changed(f,Status::LengthMismatch,"journal overflow",[](auto& a){a.p.fileBytes=std::numeric_limits<uint64_t>::max();});
        changed(f,Status::CrcMismatch,"CRC not matching independent record",[](auto& a){a.s.payloadCrc^=1;});
        // CRC zero is a valid value, not an absent-evidence sentinel.
        changed(f,Status::IdentifiedForReview,"zero CRC",[&](auto& a){
            a.s.payloadCrc=a.p.payloadCrc=0;
            a.p.identity.romCrc=a.t.identity.romCrc=0;
            if(a.s.recorded)a.s.recorded->identity.romCrc=0;
        });
    }
}
static void metadata() {
    Fixture f;
    changed(f,Status::HeaderMismatch,"missing capture",[](auto& a){a.p.capture.reset();});
    changed(f,Status::HeaderMismatch,"missing decoded fields",[](auto& a){a.s.recorded.reset();});
    for(auto member:{&m::Capture::session,&m::Capture::generation,&m::Capture::operation}) {
        changed(f,Status::HeaderMismatch,"zero source token",[&](auto& a){(*a.p.capture).*member=0;});
        changed(f,Status::HeaderMismatch,"zero recorded token",[&](auto& a){a.s.recorded->capture.*member=0;});
        changed(f,Status::HeaderMismatch,"conflicting source token",[&](auto& a){++(a.s.recorded->capture.*member);});
        changed(f,Status::IdentifiedForReview,"only historical token comparison",[&](auto& a){
            (*a.p.capture).*member=std::numeric_limits<uint64_t>::max();
            a.s.recorded->capture.*member=(*a.p.capture).*member;
        });
    }
    changed(f,Status::HeaderMismatch,"header CRC",[](auto& a){a.s.recorded->identity.romCrc^=1;});
    changed(f,Status::HeaderMismatch,"header ROM size",[](auto& a){++a.s.recorded->identity.romBytes;});
    changed(f,Status::HeaderMismatch,"header medium",[](auto& a){a.s.recorded->identity.medium=Medium::BatterylessNor;});
    changed(f,Status::HeaderMismatch,"header type",[](auto& a){a.s.recorded->identity.payload=Payload::Flash;});
    changed(f,Status::HeaderMismatch,"header SAVE size",[](auto& a){a.s.recorded->identity.bytes*=2;});
    changed(f,Status::HeaderMismatch,"header profile",[](auto& a){a.s.recorded->identity.profile="synthetic-P2";});
    changed(f,Status::HeaderMismatch,"header layout",[](auto& a){a.s.recorded->identity.layout="linear-v2";});
    for(auto e:{Encoding::RawGame,Encoding::RawPhysical}) {
        Fixture r(e);
        changed(r,Status::HeaderMismatch,"raw with source tokens",[](auto& a){a.p.capture=m::Capture{1,2,3};});
        changed(r,Status::HeaderMismatch,"raw with decoded header",[](auto& a){a.s.recorded=m::Metadata{a.p.identity,{1,2,3}};});
    }
}
static void shapes() {
    for(auto e:{Encoding::RawGame,Encoding::RawPhysical,Encoding::B2sv1}) {
        for(auto med:{Medium::Separate,Medium::BatterylessNor,Medium::Unknown,Medium::None,static_cast<Medium>(9)})
        for(auto kind:{Payload::Sram,Payload::Flash,Payload::Eeprom,Payload::Unknown,Payload::None,static_cast<Payload>(9)})
        for(uint32_t size:{0u,1u,255u,256u,257u,511u,512u,513u,1024u,2048u,4096u,8192u,16384u,32768u,65535u,65536u,65537u,131071u,131072u,131073u,0xffffffffu}) {
            Fixture f(e,med,kind,size);
            const bool sram=kind==Payload::Sram&&(size==256||size==512||size==1024||size==2048||size==4096||size==8192||size==16384||size==32768||size==65536);
            const bool flash=kind==Payload::Flash&&(size==65536||size==131072);
            const bool ee=kind==Payload::Eeprom&&(size==512||size==8192);
            const bool legal=(med==Medium::Separate&&(sram||flash||ee))||(med==Medium::BatterylessNor&&sram);
            expect(f,!legal?Status::InvalidIdentity:
                e==Encoding::RawGame&&med==Medium::BatterylessNor?Status::UnsupportedRepresentation:Status::IdentifiedForReview,"shape matrix");
        }
    }
    Fixture f;
    for(uint32_t len:{0u,1u,191u,192u,193u,33554432u,33554433u,0xffffffffu}) {
        const auto result=len>=192&&len<=33554432?Status::IdentifiedForReview:Status::InvalidIdentity;
        changed(f,result,"ROM boundary (both)",[&](auto& a){
            a.p.identity.romBytes=a.t.identity.romBytes=a.s.recorded->identity.romBytes=len;
        });
    }
    for(auto s:{std::string(),std::string(" \r\t\n"),std::string("ab\0cd",5),std::string(65,'P'),std::string(64,'P'),std::string("P")}) {
        auto expected=s=="P"||s==std::string(64,'P')?Status::IdentifiedForReview:Status::InvalidIdentity;
        for(auto member:{&m::Identity::profile,&m::Identity::layout}) {
            changed(f,expected,"tag boundary",[&](auto& a){
                a.p.identity.*member=a.t.identity.*member=a.s.recorded->identity.*member=s;
            });
            if(expected==Status::InvalidIdentity) {
                changed(f,expected,"bad target tag",[&](auto& a){a.t.identity.*member=s;});
                changed(f,expected,"bad source tag",[&](auto& a){a.p.identity.*member=s;});
            }
        }
    }
    changed(f,Status::InvalidIdentity,"target unknown alone",[](auto& a){a.t.identity.medium=Medium::Unknown;});
    changed(f,Status::InvalidIdentity,"source unknown alone",[](auto& a){a.p.identity.payload=Payload::Unknown;});
}
int main() {
    check(m::match({}, {}, {})!=Status::IdentifiedForReview,"default fails closed");
    evidence();metadata();shapes();
    std::cout<<"PASS: "<<cases<<" identity/provenance cases plus default rejection\n";
}
