// SPDX-License-Identifier: GPL-3.0-or-later
#include "report_io.h"
#include <cassert>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>
using namespace b2se;
namespace fs=std::filesystem;

// Optional standalone fault injection; the shared runner needs no changes.
#ifdef B2S_REVIEW_DIRECTORY_FAULTS
#include <dirent.h>
namespace {
enum class DirFault {None,Open,ReadFirst,ReadMiddle,ReadEof,Close,ReadAndClose,Observe};
DirFault dirFault=DirFault::None;
unsigned scans=0, reads=0, closed=0;
DIR* faultDir=nullptr;
}
extern "C" {
DIR* __real_opendir(const char*);
dirent* __real_readdir(DIR*);
int __real_closedir(DIR*);
DIR* __wrap_opendir(const char* path){
    if(dirFault==DirFault::None||++scans!=1)return __real_opendir(path);
    if(dirFault==DirFault::Open){errno=EACCES;return nullptr;}
    reads=0;faultDir=__real_opendir(path);return faultDir;
}
dirent* __wrap_readdir(DIR* d){
    if(d!=faultDir)return __real_readdir(d);
    if((dirFault==DirFault::ReadFirst&&reads==0)||
       ((dirFault==DirFault::ReadMiddle||dirFault==DirFault::ReadAndClose)&&reads==3)){
        errno=EIO;return nullptr;
    }
    ++reads;
    auto e=__real_readdir(d);
    if(!e&&dirFault==DirFault::ReadEof)errno=EIO;
    return e;
}
int __wrap_closedir(DIR* d){
    const bool injected=d==faultDir;
    int result=__real_closedir(d);
    if(!injected)return result;
    faultDir=nullptr;++closed;
    if(dirFault==DirFault::Close||dirFault==DirFault::ReadAndClose){errno=ENOSPC;return -1;}
    return result;
}
}
#endif


static std::string change(std::string s,const std::string& key,const std::string& value){
    s.resize(s.rfind("BODY_CRC32="));
    const auto token="\n"+key+"=";
    auto at=s.find(token);
    assert(at!=std::string::npos);
    at+=token.size();
    s.replace(at,s.find('\n',at)-at,value);
    char footer[64];
    snprintf(footer,sizeof footer,"BODY_CRC32=%08X\nREPORT_END\n",
             crc32Update(0xffffffffu,(const uint8_t*)s.data(),s.size())^0xffffffffu);
    return s+footer;
}
int main(int argc,char** argv){
    assert(argc==2);
    const std::string dir=argv[1];
    auto suite=[&](uint32_t crc,const char* name){
        Cart c{};
        RomInfo rom{};
        rom.bytes=8192;rom.crc=crc;
        c.clockOk=c.timing.active=true;
        c.session.mode="suite_read";
        c.session.sourceCloseAttempted=true;
        assert(sdSessionCheck(dir,c.session));
        c.session.stages="SESSION_checks=PASS\nSESSION_FILE_READ=PASS\nSESSION_READBACK=PASS\nSESSION_REPORT=RUNNING\n";
        for(auto k:{"DETECT","FILE_CHECK","SAVE","NOR","WRITE","VERIFY","INIT"})
            c.session.stages+=std::string("SESSION_")+k+"=SKIP\n";
        auto& b=c.readback;
        b.attempted=b.complete=b.passed=true;
        b.expectedBytes=b.checkedBytes=rom.bytes;
        b.expectedCrc=b.fileCrc=b.cartCrc=crc;
        b.reason="all source bytes match";
        Receipt r;
        auto text=formatReport(c,&rom);
        assert(writeSuiteReport(dir,text,r)&&r.name==name);
        return text;
    };
    SessionTrace t;
    auto valid=[&](const char* name,const char* last,uint32_t crc){
        assert(reviewSuite(dir,t)&&t.priorName==name&&t.sdFile==last);
        assert(t.sdPassed&&t.sdVerified==10&&t.priorValid&&t.priorCrc==crc);
        assert(!strcmp(t.sdStage,"previous batch verified")&&!t.priorSummary.empty());
    };
    suite(1,"S6060000.TXT");
    valid("S6060000.TXT","T6060009.TXT",1);
    // A gap in S numbering is legal. Newer unrelated T files must be ignored.
    std::ofstream(dir+"S6060001.TMP")<<"busy";
    auto body=suite(2,"S6060002.TXT");
    Receipt r;unsigned count=0;
    assert(sdBatch(dir,true,r,count)&&count==10);
    auto good=[&](){valid("S6060002.TXT","T6060019.TXT",2);};
    good();
    auto broken=[&](int code){
        assert(!reviewSuite(dir,t)&&!t.sdPassed&&t.priorValid&&t.sdVerified==3);
        assert(t.priorName=="S6060002.TXT"&&t.sdFile=="T6060013.TXT");
        assert(!strcmp(t.sdStage,"previous test file")&&t.sdError==code);
    };
    auto file=dir+"T6060013.TXT";
    fs::rename(file,file+".bak");
    broken(ENOENT);
    fs::copy_file(dir+"T6060003.TXT",file);
    broken(EIO);
    fs::remove(file);
    fs::rename(file+".bak",file);
    auto rejected=[&](const std::string& text,const char* stage,int code){
        auto save=[&](const std::string& s){
            std::ofstream out(dir+"S6060002.TXT",std::ios::binary);
            out<<s;out.close();assert(out);
        };
        good();t.priorMatched=true;
        save(text);
        assert(!reviewSuite(dir,t)&&t.priorName=="S6060002.TXT");
        assert(!strcmp(t.sdStage,stage)&&t.sdError==code);
        assert(!t.sdPassed&&!t.sdVerified&&!t.priorValid&&!t.priorMatched);
        assert(t.priorSummary.empty()&&t.sdFile.empty()&&!t.priorBytes&&!t.priorCrc);
        save(body);
    };
    rejected(body+"extra","previous CRC/footer",EIO);
    rejected(change(body,"SESSION_checks","PASS\nSESSION_checks=PASS"),"previous fields",EINVAL);
    rejected(change(body,"SESSION_SD_error","5"),"inconsistent stages",EINVAL);
    rejected(change(body,"SESSION_SD_attempted","0"),"inconsistent stages",EINVAL);
    rejected(change(body,"SESSION_SD_stage","create"),"inconsistent stages",EINVAL);
    rejected(change(body,"READBACK_attempted","0"),"inconsistent stages",EINVAL);
    rejected(change(body,"READBACK_first_bad","00000001"),"inconsistent stages",EINVAL);
    rejected(change(body,"SESSION_SD_last","T6060018.TXT"),"bad batch ID",EINVAL);
    rejected(change(body,"ROM_crc","invalid"),"previous incomplete",EINVAL);
    rejected(change(body,"SD_cache_mode","invalid"),"previous cache mode",EINVAL);
    rejected(change(change(body,"SD_cache_mode","bypass"),"SESSION_mode","suite_write"),"previous cache mode",EINVAL);
    std::ofstream(dir+"S6060002.TXT")<<change(body,"SD_cache_mode","bypass");
    good();assert(t.priorSummary.find("PREVIOUS_SD_cache_mode=bypass\n")!=std::string::npos);
    std::ofstream(dir+"S6060002.TXT")<<body;
    good();
    // SD-04: old S directory length survives but data becomes a prefix of Y.
    static std::string prior;
    static unsigned calls,damage;
    prior=dir+t.priorName;
    auto inject=[](const char* path,const std::string& s,const char** stage,int* err){
        if(!storeTxt(path,s,stage,err))return false;
        if(++calls==damage){
            auto n=fs::file_size(prior);
            std::ofstream out(prior,std::ios::binary);
            out.write(s.data(),n);out.close();assert(out);
        }
        return true;
    };
    const auto review=change(body,"SESSION_mode","review\nPREVIOUS_report="+t.priorName);
    assert(review.size()>body.size());
    calls=0;damage=1;
    bool saved=writeNumbered(dir,review,r,inject,&t);
    assert(fs::file_size(prior)==body.size());
    assert(!saved&&r.error==EIO&&!strcmp(r.stage,"S after B"));
    assert(calls==1&&!fs::exists(dir+"R6060000.TXT"));
    assert(!writeNumbered(dir,review,r,inject,&t)&&calls==1&&!strcmp(r.stage,"S before B"));
    auto restore=[&](){std::ofstream(prior,std::ios::binary)<<body;};
    restore();calls=0;damage=2;
    assert(!writeNumbered(dir,review,r,inject,&t)&&calls==2&&!strcmp(r.stage,"S after R"));
    restore();calls=0;damage=0;
    assert(writeNumbered(dir,review,r,inject,&t)&&calls==2);
    good();
    fs::remove(prior);
    assert(!writeNumbered(dir,review,r,inject,&t)&&calls==2&&r.error==ENOENT);
    restore();
    // QA-15: incomplete attempts are evidence, not a successful receipt.
    // Earlier valid files must not mask a newer visible attempt.
    unsigned qa15cases=0,qa15bad=0;
    auto qa15=[&](const char* label,bool ok){
        ++qa15cases;if(!ok)++qa15bad;
        printf("QA-15 DS %s: %s\n",label,ok?"OK":"BUG");
    };
    {
        auto writeTemp=[&](const std::string& name,const std::string& data){
            std::ofstream f(dir+name,std::ios::binary);f<<data;f.close();assert(f);
        };
        auto readTemp=[&](const std::string& name){
            std::ifstream f(dir+name,std::ios::binary);assert(f);
            return std::string(std::istreambuf_iterator<char>(f),{});
        };
        // #196: only the exact T batch linked from S is relevant to Y.
        unsigned linkedCases=0,linkedBad=0;
        auto linked=[&](const std::string& label,bool ok){
            ++linkedCases;if(!ok)++linkedBad;
            printf("#196 %s: %s\n",label.c_str(),ok?"OK":"BUG");
        };
        good();
        const std::string linkedPrefix=t.sdFile.substr(0,4),linkedSuite=t.priorName,linkedLast=t.sdFile;
        auto canonical=[&](unsigned k){
            char name[16];snprintf(name,sizeof name,"%s%04u.TXT",linkedPrefix.c_str(),k);return std::string(name);
        };
        auto tempName=[&](unsigned k,bool lower){
            auto name=canonical(k);name.replace(9,3,"TMP");
            if(lower)for(char& ch:name)if(ch>='A'&&ch<='Z')ch=char(ch-'A'+'a');
            return name;
        };
        auto rejectTemp=[&](unsigned k){
            bool ok=reviewSuite(dir,t);
            return !ok&&!t.sdPassed&&t.priorValid&&!t.priorMatched&&!t.sdVerified&&
                   t.priorName==linkedSuite&&t.priorCrc==2&&t.priorBody==body&&
                   t.sdFile==canonical(k)&&!strcmp(t.sdStage,"previous test temporary")&&t.sdError==EEXIST;
        };
        for(unsigned k=10;k<=19;++k)for(bool lower:{false,true}){
            const auto name=tempName(k,lower);
            const std::string bytes=lower?"":"unfinished";
            auto before=readTemp(canonical(k));
            good();t.priorMatched=true;writeTemp(name,bytes);
            linked(name,rejectTemp(k)&&readTemp(name)==bytes&&readTemp(canonical(k))==before);
            assert(fs::remove(dir+name));good();
        }
        // A later reservation must not mask a lower, but linked, temporary file.
        auto later=tempName(23,false),mid=tempName(14,true),lastTemp=tempName(17,false);
        writeTemp(later,"later");writeTemp(mid,"linked");
        linked("linked and later",rejectTemp(14));
        writeTemp(lastTemp,"linked too");
        linked("multiple linked",rejectTemp(17));
        assert(fs::remove(dir+mid));assert(fs::remove(dir+lastTemp));
        const auto earlier=tempName(3,false),other=std::string("T6030014.TMP"),malformed=tempName(14,false)+".bak";
        writeTemp(earlier,"earlier");writeTemp(other,"other version");
        writeTemp(malformed,"not exact");
        linked("unrelated reservations",reviewSuite(dir,t)&&t.sdPassed&&t.sdVerified==10&&t.sdFile==linkedLast);
        for(const auto& n:{later,earlier,other,malformed})assert(fs::remove(dir+n));
#ifdef B2S_REVIEW_DIRECTORY_FAULTS
        for(auto fault:{DirFault::Open,DirFault::ReadFirst,DirFault::ReadMiddle,DirFault::ReadEof,
                        DirFault::Close,DirFault::ReadAndClose}){
            good();t.priorMatched=true;scans=reads=closed=0;faultDir=nullptr;dirFault=fault;
            const bool ok=reviewSuite(dir,t);
            dirFault=DirFault::None;
            const int expected=fault==DirFault::Open?EACCES:fault==DirFault::Close?ENOSPC:EIO;
            linked("directory fault "+std::to_string(static_cast<int>(fault)),
                   !ok&&!t.sdPassed&&!t.priorValid&&!t.priorMatched&&!t.sdVerified&&t.sdFile.empty()&&
                   t.priorName.empty()&&t.priorBody.empty()&&
                   !strcmp(t.sdStage,"suite directory")&&t.sdError==expected&&scans==1&&
                   closed==(fault==DirFault::Open?0u:1u)&&!faultDir);
            good();
        }
        // The pre-existing S scan must also supply the T reservations: avoid
        // shifting the allocation/read-fault boundary in the session tests.
        for(bool reserved:{false,true}){
            if(reserved)writeTemp(mid,"linked");
            scans=reads=closed=0;faultDir=nullptr;dirFault=DirFault::Observe;
            const bool ok=reserved?rejectTemp(14):reviewSuite(dir,t)&&t.sdPassed;
            dirFault=DirFault::None;
            linked(reserved?"one scan with TMP":"one scan clean",ok&&scans==1&&closed==1&&!faultDir);
            if(reserved)assert(fs::remove(dir+mid));
        }
#endif
        printf("#196 linked T: %u cases; %u unexpected results\n",linkedCases,linkedBad);
        fflush(stdout);
        assert(!linkedBad);
    }
    auto tmpWrite=[&](const std::string& name,const std::string& data){
        std::ofstream f(dir+name,std::ios::binary);f<<data;f.close();assert(f);
    };
    auto tmpRead=[&](const std::string& name){
        std::ifstream f(dir+name,std::ios::binary);assert(f);
        return std::string(std::istreambuf_iterator<char>(f),{});
    };
    tmpWrite("S6060007.TMP",body);
    bool reviewedTemp=reviewSuite(dir,t);
    qa15("higher S TMP",!reviewedTemp&&!t.priorValid&&!t.sdPassed&&!t.sdVerified&&t.priorName=="S6060007.TXT"&&
         !strcmp(t.sdStage,"previous temporary")&&t.sdError==EEXIST&&tmpRead("S6060007.TMP")==body);
    fs::remove(dir+"S6060007.TMP");
    tmpWrite("S6060002.TMP",body);
    reviewedTemp=reviewSuite(dir,t);
    qa15("same S TMP and TXT",!reviewedTemp&&!t.priorValid&&!t.sdPassed&&t.priorName=="S6060002.TXT"&&
         !strcmp(t.sdStage,"previous temporary")&&tmpRead("S6060002.TXT")==body);
    fs::remove(dir+"S6060002.TMP");
    good();qa15("older S TMP allowed",t.priorName=="S6060002.TXT");
    tmpWrite("S6060006.tmp",body);
    reviewedTemp=reviewSuite(dir,t);
    qa15("lowercase higher S TMP",!reviewedTemp&&!t.priorValid&&t.priorName=="S6060006.TXT");
    fs::remove(dir+"S6060006.tmp");
    tmpWrite("T6060045.TMP","pending");
    bool batch=sdBatch(dir,false,r,count);
    qa15("higher T TMP",!batch&&count==0&&r.name=="T6060045.TXT"&&!strcmp(r.stage,"SD temporary")&&r.error==EEXIST);
    good();qa15("explicit linked T unchanged",t.priorValid&&t.sdFile=="T6060019.TXT");
    fs::remove(dir+"T6060045.TMP");
    tmpWrite("T6060023.TMP","pending");
    batch=sdBatch(dir,false,r,count);
    qa15("same T batch TMP and TXT",!batch&&count==0&&r.name=="T6060023.TXT"&&!strcmp(r.stage,"SD temporary")&&
         tmpRead("T6060023.TMP")=="pending");
    fs::remove(dir+"T6060023.TMP");
    assert(sdBatch(dir,false,r,count)&&count==10);qa15("clean latest T",r.name=="T6060029.TXT");
    tmpWrite("S6060007.TMP",body);
    bool storedSuite=writeSuiteReport(dir,body,r);
    qa15("new S after reserved higher attempt",storedSuite&&r.name=="S6060008.TXT"&&tmpRead("S6060007.TMP")==body);
    fs::remove(dir+"S6060007.TMP");
    tmpWrite("T6060045.TMP","pending");
    batch=sdBatch(dir,true,r,count);
    qa15("new T batch after reserved higher attempt",batch&&count==10&&r.name=="T6060059.TXT"&&tmpRead("T6060045.TMP")=="pending");
    fs::remove(dir+"T6060045.TMP");
    // Exhaustion must not silently reuse a lower index or older completed batch.
    tmpWrite("S6069999.TMP","pending");
    storedSuite=writeSuiteReport(dir,body,r);
    qa15("S numbering exhausted",!storedSuite&&r.error==EEXIST&&tmpRead("S6069999.TMP")=="pending");
    tmpWrite("T6069999.TMP","pending");
    batch=sdBatch(dir,true,r,count);
    qa15("T numbering exhausted",!batch&&count==0&&r.error==ENOSPC&&tmpRead("T6069999.TMP")=="pending");
    printf("QA-15 DS: %u cases; %u unexpected results\n",qa15cases,qa15bad);
    assert(!qa15bad);
    puts("PASS SD-04: S before B, same-size Y prefix after B/R, missing S, clean pair");
    puts("PASS REV-01: newest S, exact T batch, gaps, swapped T, duplicate, footer, inconsistent stages and cleared summary");
}
