// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "old_rom_identity.h"
#include "save_backup.h"
#include "save_detect.h"
#include "flasher.h"

// #88 / 05a-11b. The catalogue must describe independently established
// physical board revisions. Never populate it from ROM requirements, a
// passive SAVE hint, a NOR match or the user's selected mode.
namespace b2se::old_save {
namespace sb = save_backup;
namespace sd = save_detect;
struct Revision {
    std::string board, revision;
    std::array<uint16_t,4> jedec{};
    uint32_t physicalBytes=0, sectorBytes=0;
    NorDriver driver=NorDriver::None;
    sd::Kind kind=sd::Kind::Unknown;
    uint32_t saveBytes=0;
    // Positive evidence for both mappings, including all wired address lines.
    bool linearRom=false, separateLinearSram=false;
};
struct Observation {
    std::string board, revision;
    uint64_t session=0, generation=0, operation=0;
    bool independent=false, stable=false, conflict=false, readArray=false;
};
// A live monitor must revoke the observation on removal, re-selection,
// read-mode loss, cancellation or error. It must also bind this particular
// bus and Cart scan to the current operation. No production DS monitor or
// physical board entries are claimed by this module.
using Live = bool(*)(void*, const Bus&, const Cart&, const Observation&);
// Single-threaded integration boundary. Bind one action BEFORE capture.
// The caller owns the context and must freeze its target/route for the
// operation. allowed must check all independent policy and target evidence
// without I/O or UI. first must dispatch immediately, without yielding.
// No production command is registered by default.
struct FirstAction {
    void* context=nullptr;
    bool (*allowed)(void*,const Bus&,const Cart&,const sb::Attempt&)=nullptr;
    bool (*first)(void*,Bus&)=nullptr;
    // Optional final source-file recheck before the non-yielding command.
    bool (*recheck)(void*)=nullptr;
};
enum class Dispatch { Unavailable, Stale, OldImage, Backup, Denied, CommandFailed, Started };
enum class State { Unconfirmed, Ambiguous, Mapping, Unsupported, Stale,
                   OldImage, Mismatch, Backup, Captured };
struct Result {
    State state=State::Unconfirmed;
    old_rom::Result rom{};
    sb::CaptureResult backup{sb::Status::InvalidIdentity,{}};
    sb::Attempt attempt{};
};
inline bool validLabel(const std::string& s) {
    return !s.empty() && s.size()<=31 &&
           s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-")==std::string::npos;
}
// A reader is bound once. Failed liveness checks stay failed even if the
// original board is subsequently reinserted. Create a new operation to retry.
class SramSource final : public sb::ReadOnlySource {
    Bus& bus_;
    const Cart& cart_;
    const Observation seen_;
    Live live_;
    void* ctx_;
    WriteStop* stop_;
    bool started_=false, revoked_=false, bound_=false;
    sb::Attempt attempt_{};
    Revision board_{};
    old_rom::Tail tail_=old_rom::Tail::Erased;
    const FirstAction action_;
    sb::Receipt receipt_{};
    bool pending_=false;
    bool active() {
        if (revoked_ || !live_ || (stop_ && (stop_->requested || stop_->stopped)) ||
            !live_(ctx_,bus_,cart_,seen_)) revoked_=true;
        return !revoked_;
    }
    static bool checkRom(void* ctx,const old_rom::Lease&) {
        return static_cast<SramSource*>(ctx)->active();
    }
    // Retain the header actually compared by verify(), never take a fresh
    // baseline after comparison. This is a veto only: identical headers
    // cannot establish insertion continuity, board revision or SAVE type.
    std::array<uint16_t,96> header_{};
    class ComparedRom final : public old_rom::ReadOnlyRom {
        SramSource& owner_;
        old_rom::BusReader reader_;
    public:
        ComparedRom(SramSource& owner,const old_rom::Lease& lease)
            :owner_(owner),reader_(owner.bus_,lease,checkRom,&owner){}
        bool current(const old_rom::Lease& lease) override {return reader_.current(lease);}
        bool readWord(uint32_t w,uint16_t& value) override {
            if(!reader_.readWord(w,value)) return false;
            if(w<owner_.header_.size()) owner_.header_[w]=value;
            return true;
        }
    };
    bool sameHeader() {
        for(uint32_t w=0;w<header_.size();++w)
            if(!active() || bus_.readRom(w)!=header_[w]) return false;
        return active();
    }
    bool mapping() const {
        const auto& c=cart_; const auto& b=board_;
        return b.linearRom && b.separateLinearSram && !c.externalProfile && !c.special && !c.capacityUncertain &&
               canTestNor(c) && c.cfi.bytes<MaxRom && c.cfi.bytes==b.physicalBytes &&
               c.romLimit==b.physicalBytes && c.profileMin==b.physicalBytes &&
               c.profileMax==b.physicalBytes && c.cfi.regions[0].bytes==b.sectorBytes &&
               c.driver==b.driver && c.maker && c.maker!=0xffff && c.device && c.device!=0xffff &&
               b.jedec==std::array<uint16_t,4>{c.maker,c.device,c.extended1,c.extended2} &&
               !c.programmed && !c.romTest.attempted && !c.saveTest.attempted &&
               !c.save.tested && !c.save.bytes && c.save.type==SaveType::Unknown && !c.save.rawId;
    }
    bool ready() {
        if (!bound_ || revoked_) return false;
        if (stopWrite(stop_) || !active() || !mapping() || !sameHeader()) revoked_=true;
        return !revoked_;
    }
public:
    SramSource(Bus& bus,const Cart& cart,const Observation& seen,Live live,void* ctx,
               WriteStop* stop=nullptr,FirstAction action={})
        :bus_(bus),cart_(cart),seen_(seen),live_(live),ctx_(ctx),stop_(stop),action_(action){}
    // A negative check for later phase boundaries only. This cannot
    // reactivate a reader or establish liveness after dispatch.
    bool retainsMapping() const {return receipt_.valid() && mapping();}
    SramSource(const SramSource&)=delete;
    SramSource& operator=(const SramSource&)=delete;
    bool current(const sb::Attempt& a) override {
        const auto& b=attempt_;
        return ready() && a.session==b.session && a.generation==b.generation &&
               a.operation==b.operation && a.safeRead && !a.oldNoSaveProven &&
               a.old.romBytes==b.old.romBytes && a.old.romCrc==b.old.romCrc &&
               a.old.medium==sb::Medium::Separate && a.old.payload==sb::Payload::Sram &&
               a.old.bytes==b.old.bytes && a.old.profile==b.old.profile && a.old.layout==b.old.layout;
    }
    std::ptrdiff_t readAt(uint32_t offset,uint8_t* data,size_t count) override {
        if (!ready() || offset>board_.saveBytes) return -1;
        if (offset==board_.saveBytes || !count) return 0;
        if (!data || count>board_.saveBytes-offset) return -1;
        for (size_t i=0;i<count;++i) {
            if (!active()) return -1;
            data[i]=bus_.readSave(offset+uint32_t(i));
        }
        return ready()?std::ptrdiff_t(count):-1;
    }
    // Resolve uniqueness BEFORE checking NOR. Copy the one matched profile,
    // then derive the backup identity from a fresh comparison on the same bus.
    Result capture(const std::vector<Revision>& catalog,FILE* oldFile,
                   sb::FileOps& files,const std::string& path,Progress cb=nullptr) {
        Result r;
        if (started_) {r.state=State::Stale;return r;}
        started_=true;
        if (!seen_.session || !seen_.generation || !seen_.operation || !seen_.independent ||
            !seen_.stable || seen_.conflict || !seen_.readArray ||
            !validLabel(seen_.board) || !validLabel(seen_.revision)) return r;
        if (stopWrite(stop_) || !active()) {r.state=State::Stale;return r;}
        const Revision* match=nullptr;
        for (const auto& p:catalog) {
            if (p.board!=seen_.board || p.revision!=seen_.revision) continue;
            if (match) {r.state=State::Ambiguous;return r;}
            match=&p;
        }
        if (!match) return r;
        board_=*match;
        if (!mapping()) {r.state=State::Mapping;return r;}
        sd::Evidence e{};
        e.session=seen_.session;e.stable=seen_.stable;
        e.profile={sd::State::Verified,e.session,seen_.independent,1,true,board_.kind,board_.saveBytes};
        const auto d=sd::detect(e);
        if (d.kind!=sd::Kind::SramFram || !d.bytes || d.confidence!=sd::Confidence::ProfileConfirmed) {
            r.state=State::Unsupported;return r;
        }
        old_rom::Lease lease{e.session,seen_.generation,seen_.operation,board_.physicalBytes,
                             cart_.romLimit,board_.linearRom,seen_.readArray};
        ComparedRom reader(*this,lease);
        r.rom=old_rom::verify(reader,lease,oldFile,cb,stop_,board_.sectorBytes);
        if (r.rom.status!=old_rom::Status::Matched) {r.state=State::OldImage;return r;}
        tail_=r.rom.tail;
        const auto& image=r.rom.image;
        // Preserve the entire physical window, even for old None or a smaller
        // old game. Refuse a possible protocol conversion or unknown layout.
        if (!explicitNoSave(image) &&
            (image.save.type!=SaveType::Sram || image.save.bytes>*d.bytes)) {
            r.state=State::Mismatch;return r;
        }
        attempt_.session=lease.session;attempt_.generation=lease.generation;
        attempt_.operation=lease.operation;attempt_.safeRead=true;
        attempt_.old={image.crc,image.bytes,sb::Medium::Separate,sb::Payload::Sram,*d.bytes,
                      board_.board+"/"+board_.revision,"sram-linear-v1"};
        bound_=true;
        r.backup=sb::capture(files,*this,attempt_,path);
        if (r.backup.status!=sb::Status::Verified || !r.backup.receipt.valid()) {
            revoked_=true;r.state=State::Backup;return r;
        }
        receipt_=r.backup.receipt;
        pending_=true;
        r.attempt=attempt_;r.state=State::Captured;
        return r;
    }

    // The receipt stays reusable for inspection, never for dispatch. Claim
    // before the first poll/file callback. Every exit spends the attempt.
    Dispatch dispatch(FILE* oldFile,sb::FileOps& files,Progress cb=nullptr) {
        if(!pending_) return Dispatch::Unavailable;
        pending_=false;
        auto finish=[this](Dispatch status){revoked_=true;return status;};
        if(!action_.allowed || !action_.first || !stop_)
            return finish(Dispatch::Denied);
        if(!current(attempt_)) return finish(Dispatch::Stale);
        const old_rom::Lease lease{seen_.session,seen_.generation,seen_.operation,
            board_.physicalBytes,cart_.romLimit,board_.linearRom,seen_.readArray};
        // Do not replace the original header baseline on recheck.
        old_rom::BusReader reader(bus_,lease,checkRom,this);
        const auto rom=old_rom::verify(reader,lease,oldFile,cb,stop_,board_.sectorBytes);
        if(rom.status!=old_rom::Status::Matched || rom.tail!=tail_ || rom.image.bytes!=attempt_.old.romBytes ||
           rom.image.crc!=attempt_.old.romCrc) return finish(Dispatch::OldImage);
        if(sb::verifyPrerequisite(files,*this,attempt_,&receipt_)!=sb::Status::Verified)
            return finish(Dispatch::Backup);
        if(!action_.allowed(action_.context,bus_,cart_,attempt_))
            return finish(Dispatch::Denied);
        if(!current(attempt_) || stop_->requested || stop_->stopped)
            return finish(Dispatch::Stale);
        if(action_.recheck) {
            if(!action_.recheck(action_.context)) return finish(Dispatch::Denied);
            if(!active() || !mapping() || !sameHeader() || stop_->requested || stop_->stopped)
                return finish(Dispatch::Stale);
        }
        revoked_=true;
        return action_.first(action_.context,bus_)?Dispatch::Started:Dispatch::CommandFailed;
    }
};
} // namespace b2se::old_save
