// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "old_save_source.h"
#include <utility>

namespace b2se::old_save {
// One owner per insertion session. The live monitor must bind selection,
// scan and operation, including changes while reading either file.
class QuickSession final {
    const uint64_t session_;
    uint64_t last_=0, generation_=0;
    bool running_=false;
    friend class QuickBackup;
public:
    explicit QuickSession(uint64_t session):session_(session){}
    QuickSession(const QuickSession&)=delete;
    QuickSession& operator=(const QuickSession&)=delete;
private:
    bool claim(const Observation& s) {
        if(running_ || !session_ || session_!=s.session || !s.generation ||
           s.generation<generation_ || s.operation<=last_) return false;
        last_=s.operation;generation_=s.generation;running_=true;
        return true;
    }
    void finish(){running_=false;}
};

// Only separate linear SRAM/FRAM. No DS wiring or real profiles here.
// Keep the scan immutable while Quick prepares a working copy. Intercept
// the first actual write, including NOR reset paths, after UI callbacks.
// Never pause for file I/O in the middle of a bus command sequence.
class QuickBackup final : private Bus {
    Bus& bus_;
    const Cart& scan_;
    const Observation seen_;
    Live live_;
    void* context_;
    WriteStop& stop_;
    sb::FileOps& files_;
    FILE* const old_;
    FILE* const target_;
    const RomInfo selected_;
    RomInfo actual_{};
    SramSource source_;
    bool used_=false, entering_=false, opened_=false, failed_=false;
    bool save_=false, clearedPhase_=false, programStarted_=false;
    const Cart* active_=nullptr;
    sb::Receipt receipt_{};
    sb::Identity original_{};
    old_rom::Tail tail_=old_rom::Tail::Erased;
    static bool current(void* ctx,const old_rom::Lease&) {
        auto& q=*static_cast<QuickBackup*>(ctx);
        return !q.failed_ && !q.stop_.requested && !q.stop_.stopped &&
               q.live_(q.context_,q.bus_,q.scan_,q.seen_);
    }
    // Only sectors covered by the final programRomImpl verification belong
    // to the new image. Other sectors can still hold NOR test markers.
    bool newRomMatches(const old_rom::Lease& lease) {
        const uint32_t sector=scan_.cfi.regions[0].bytes;
        const uint32_t end=((selected_.bytes+sector-1)/sector)*sector;
        if(end>lease.mappedBytes || ferror(target_) || fseek(target_,0,SEEK_SET)) return false;
        std::array<uint8_t,4096> buf{};
        uint32_t crc=0xffffffffu;
        for(uint32_t pos=0;pos<end;pos+=buf.size()) {
            if(stopWrite(&stop_) || !current(this,lease)) return false;
            const uint32_t n=std::min<uint32_t>(buf.size(),end-pos);
            const uint32_t len=pos<selected_.bytes?std::min(n,selected_.bytes-pos):0;
            buf.fill(0xff);
            if(len && fread(buf.data(),1,len,target_)!=len) return false;
            crc=crc32Update(crc,buf.data(),len);
            if(!bus_.matchesRom(pos/2,n/2,buf.data())) return false;
        }
        return fgetc(target_)==EOF && !ferror(target_) && (crc^0xffffffffu)==selected_.crc;
    }
    // SRAM test -> NOR still has the old image. NOR -> SAVE clear must
    // instead have the new image. Neither phase has the original SRAM.
    bool transition(bool toSave) {
        if(clearedPhase_ || explicitNoSave(selected_) || stopWrite(&stop_)) return false;
        const old_rom::Lease lease{seen_.session,seen_.generation,seen_.operation,
            scan_.cfi.bytes,scan_.romLimit,source_.retainsMapping(),seen_.readArray};
        if(!old_rom::valid(lease) || !current(this,lease)) return false;
        if(toSave) {
            if(!newRomMatches(lease)) return false;
        } else {
            old_rom::BusReader reader(bus_,lease,current,this);
            const auto checked=old_rom::verify(reader,lease,old_,nullptr,&stop_,scan_.cfi.regions[0].bytes);
            if(checked.status!=old_rom::Status::Matched || checked.tail!=tail_ ||
               checked.image.bytes!=original_.romBytes ||
               checked.image.crc!=original_.romCrc || !recheck(this)) return false;
        }
        return receipt_.storedIntact(files_) && current(this,lease) && source_.retainsMapping() &&
               !stop_.requested && !stop_.stopped;
    }
    // testNor has already destroyed the old image. Only its complete
    // marker pattern can be expected here, including sector zero.
    bool beginProgram(const Cart& tested) {
        if(stopWrite(&stop_) || !tested.romTest.attempted || tested.romTest.badBytes ||
           tested.romTest.badBits || tested.romLimit!=scan_.romLimit ||
           !canProgram(tested,actual_)) return false;
        const old_rom::Lease lease{seen_.session,seen_.generation,seen_.operation,
            scan_.cfi.bytes,scan_.romLimit,source_.retainsMapping(),seen_.readArray};
        if(!old_rom::valid(lease) || !current(this,lease)) return false;
        old_rom::TailCheck markers(0,scan_.cfi.regions[0].bytes);
        for(uint32_t pos=0;pos<lease.mappedBytes;pos+=2) {
            if(pos%4096==0 && (stopWrite(&stop_) || !current(this,lease))) return false;
            if(!markers.accept(pos,bus_.readRom(pos/2))) return false;
        }
        const auto expected=tested.norDisjointMarkers ? old_rom::Tail::Disjoint :
                            tested.norMarkerBaseWord ? old_rom::Tail::High : old_rom::Tail::Low;
        if(markers.layout()!=expected || !receipt_.storedIntact(files_)) return false;
        // Word programming may already have read its first sector.
        const long pos=ftell(target_);
        if(pos<0 || ferror(target_) || !recheck(this) || fseek(target_,pos,SEEK_SET)) return false;
        return current(this,lease) && source_.retainsMapping() && !failed_ &&
               !stop_.requested && !stop_.stopped;
    }
    uint32_t address_=0;
    uint16_t value_=0;
    Dispatch result_=Dispatch::Unavailable;
    bool matches(const RomInfo& r) const {
        return r.ok && r.headerOk && r.exactDb && !r.rtcHint &&
               (explicitNoSave(r) || (r.save.type==SaveType::Sram && knownSaveSize(r.save))) &&
               r.bytes<=scan_.romLimit && r.bytes==selected_.bytes && r.crc==selected_.crc &&
               r.save.type==selected_.save.type && r.save.bytes==selected_.save.bytes;
    }
    static bool allowed(void* ctx,const Bus& bus,const Cart& scan,const sb::Attempt& a) {
        auto& q=*static_cast<QuickBackup*>(ctx);
        return &bus==&q.bus_ && &scan==&q.scan_ && q.entering_ && !q.failed_ && q.matches(q.actual_) &&
               q.save_==!explicitNoSave(q.selected_) &&
               (!q.save_ || q.selected_.save.bytes<=a.old.bytes);
    }
    static bool recheck(void* ctx) {
        auto& q=*static_cast<QuickBackup*>(ctx);
        return q.matches(analyzeRom(q.target_,nullptr,"QUICK BIND",&q.stop_));
    }
    static bool first(void* ctx,Bus& bus) {
        auto& q=*static_cast<QuickBackup*>(ctx);
        if(q.failed_) return false;
        if(q.save_) bus.writeSave(q.address_,uint8_t(q.value_));
        else bus.writeRom(q.address_,q.value_);
        return true;
    }
    void send(bool save,uint32_t address,uint16_t value) {
        if(failed_) return;
        if(entering_){failed_=true;return;}
        if(opened_) {
            // NOR test and programming use the same bus. The private
            // test result changes only between complete command sequences.
            const bool start=!save && !programStarted_ && active_ && active_->romTest.passed;
            if(start || save!=save_) {
                entering_=true;
                const bool ok=start ? beginProgram(*active_) : transition(save);
                entering_=false;
                if(!ok || failed_){failed_=true;stop_.requested=true;return;}
                if(start) programStarted_=true;
                save_=save;clearedPhase_=save;
            }
            if(save) bus_.writeSave(address,uint8_t(value));
            else bus_.writeRom(address,value);
            return;
        }
        entering_=true;save_=save;address_=address;value_=value;
        result_=source_.dispatch(old_,files_);
        entering_=false;
        opened_=result_==Dispatch::Started && !failed_;
        if(!opened_){failed_=true;stop_.requested=true;}
    }
    uint16_t readRom(uint32_t w) override {return failed_?0:bus_.readRom(w);}
    uint8_t readSave(uint32_t a) override {return opened_&&!failed_?bus_.readSave(a):0;}
    uint32_t clockMs() override {return bus_.clockMs();}
    void writeRom(uint32_t w,uint16_t v) override {send(false,w,v);}
    void writeSave(uint32_t a,uint8_t v) override {send(true,a,v);}
public:
    QuickBackup(Bus& bus,const Cart& scan,Observation seen,Live live,void* context,
                WriteStop& stop,sb::FileOps& files,FILE* old,FILE* target,const RomInfo& selected)
        :bus_(bus),scan_(scan),seen_(seen),live_(live),context_(context),stop_(stop),
         files_(files),old_(old),target_(target),selected_(selected),
         source_(bus,scan,seen,live,context,&stop,{this,allowed,first,recheck}){}
    Dispatch dispatchResult() const {return result_;}
    bool run(QuickSession& session,const std::vector<Revision>& catalog,const std::string& path,
             Cart& work,Progress cb=nullptr) {
        if(&work==&scan_ || used_) return false;
        used_=true;
        if(!session.claim(seen_)) return false;
        struct End { QuickSession& session; ~End(){session.finish();} } end{session};
        work=Cart{};
        if(!live_ || !target_ || !old_ || old_==target_ ||
           !matches(selected_) || stopWrite(&stop_)) return false;
        const auto backup=source_.capture(catalog,old_,files_,path,cb);
        if(backup.state!=State::Captured || !matches(analyzeRom(target_,nullptr,"TARGET",&stop_)))
            return false;
        receipt_=backup.backup.receipt;
        original_=backup.attempt.old;
        tail_=backup.rom.tail;
        Cart state=scan_;
        state.romTest={};
        active_=&state;
        const bool ok=quickProgramSramFromFile(*this,state,target_,actual_,cb,nullptr,nullptr,&stop_);
        active_=nullptr;
        work=std::move(state);
        return ok && programStarted_ && opened_ && !failed_ && matches(actual_);
    }
};
} // namespace b2se::old_save
