// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "old_save_source.h"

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
    bool save_=false;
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
        if(opened_) {
            if(save) bus_.writeSave(address,uint8_t(value));
            else bus_.writeRom(address,value);
            return;
        }
        if(entering_){failed_=true;return;}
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
        work=scan_;
        const bool ok=quickProgramSramFromFile(*this,work,target_,actual_,cb,nullptr,nullptr,&stop_);
        return ok && opened_ && !failed_ && matches(actual_);
    }
};
} // namespace b2se::old_save
