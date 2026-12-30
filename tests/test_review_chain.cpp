// SPDX-License-Identifier: GPL-3.0-or-later
#include "report_io.h"
#include <cassert>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>
using namespace b2se;
namespace fs=std::filesystem;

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
    suite(1,"S4000000.TXT");
    valid("S4000000.TXT","T4000009.TXT",1);
    // A gap in S numbering is legal. Newer unrelated T files must be ignored.
    std::ofstream(dir+"S4000001.TMP")<<"busy";
    auto body=suite(2,"S4000002.TXT");
    Receipt r;unsigned count=0;
    assert(sdBatch(dir,true,r,count)&&count==10);
    auto good=[&](){valid("S4000002.TXT","T4000019.TXT",2);};
    good();
    auto broken=[&](int code){
        assert(!reviewSuite(dir,t)&&!t.sdPassed&&t.priorValid&&t.sdVerified==3);
        assert(t.priorName=="S4000002.TXT"&&t.sdFile=="T4000013.TXT");
        assert(!strcmp(t.sdStage,"previous test file")&&t.sdError==code);
    };
    auto file=dir+"T4000013.TXT";
    fs::rename(file,file+".bak");
    broken(ENOENT);
    fs::copy_file(dir+"T4000003.TXT",file);
    broken(EIO);
    fs::remove(file);
    fs::rename(file+".bak",file);
    auto rejected=[&](const std::string& text,const char* stage,int code){
        auto save=[&](const std::string& s){
            std::ofstream out(dir+"S4000002.TXT",std::ios::binary);
            out<<s;out.close();assert(out);
        };
        good();t.priorMatched=true;
        save(text);
        assert(!reviewSuite(dir,t)&&t.priorName=="S4000002.TXT");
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
    rejected(change(body,"SESSION_SD_last","T4000018.TXT"),"bad batch ID",EINVAL);
    rejected(change(body,"ROM_crc","invalid"),"previous incomplete",EINVAL);
    rejected(change(body,"SD_cache_mode","invalid"),"previous cache mode",EINVAL);
    rejected(change(change(body,"SD_cache_mode","bypass"),"SESSION_mode","suite_write"),"previous cache mode",EINVAL);
    std::ofstream(dir+"S4000002.TXT")<<change(body,"SD_cache_mode","bypass");
    good();assert(t.priorSummary.find("PREVIOUS_SD_cache_mode=bypass\n")!=std::string::npos);
    std::ofstream(dir+"S4000002.TXT")<<body;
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
    assert(calls==1&&!fs::exists(dir+"R4000000.TXT"));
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
    auto tmpWrite=[&](const std::string& name,const std::string& data){
        std::ofstream f(dir+name,std::ios::binary);f<<data;f.close();assert(f);
    };
    auto tmpRead=[&](const std::string& name){
        std::ifstream f(dir+name,std::ios::binary);assert(f);
        return std::string(std::istreambuf_iterator<char>(f),{});
    };
    tmpWrite("S4000007.TMP",body);
    bool reviewedTemp=reviewSuite(dir,t);
    qa15("higher S TMP",!reviewedTemp&&!t.priorValid&&!t.sdPassed&&!t.sdVerified&&t.priorName=="S4000007.TXT"&&
         !strcmp(t.sdStage,"previous temporary")&&t.sdError==EEXIST&&tmpRead("S4000007.TMP")==body);
    fs::remove(dir+"S4000007.TMP");
    tmpWrite("S4000002.TMP",body);
    reviewedTemp=reviewSuite(dir,t);
    qa15("same S TMP and TXT",!reviewedTemp&&!t.priorValid&&!t.sdPassed&&t.priorName=="S4000002.TXT"&&
         !strcmp(t.sdStage,"previous temporary")&&tmpRead("S4000002.TXT")==body);
    fs::remove(dir+"S4000002.TMP");
    good();qa15("older S TMP allowed",t.priorName=="S4000002.TXT");
    tmpWrite("S4000006.tmp",body);
    reviewedTemp=reviewSuite(dir,t);
    qa15("lowercase higher S TMP",!reviewedTemp&&!t.priorValid&&t.priorName=="S4000006.TXT");
    fs::remove(dir+"S4000006.tmp");
    tmpWrite("T4000045.TMP","pending");
    bool batch=sdBatch(dir,false,r,count);
    qa15("higher T TMP",!batch&&count==0&&r.name=="T4000045.TXT"&&!strcmp(r.stage,"SD temporary")&&r.error==EEXIST);
    good();qa15("explicit linked T unchanged",t.priorValid&&t.sdFile=="T4000019.TXT");
    fs::remove(dir+"T4000045.TMP");
    tmpWrite("T4000023.TMP","pending");
    batch=sdBatch(dir,false,r,count);
    qa15("same T batch TMP and TXT",!batch&&count==0&&r.name=="T4000023.TXT"&&!strcmp(r.stage,"SD temporary")&&
         tmpRead("T4000023.TMP")=="pending");
    fs::remove(dir+"T4000023.TMP");
    assert(sdBatch(dir,false,r,count)&&count==10);qa15("clean latest T",r.name=="T4000029.TXT");
    tmpWrite("S4000007.TMP",body);
    bool storedSuite=writeSuiteReport(dir,body,r);
    qa15("new S after reserved higher attempt",storedSuite&&r.name=="S4000008.TXT"&&tmpRead("S4000007.TMP")==body);
    fs::remove(dir+"S4000007.TMP");
    tmpWrite("T4000045.TMP","pending");
    batch=sdBatch(dir,true,r,count);
    qa15("new T batch after reserved higher attempt",batch&&count==10&&r.name=="T4000059.TXT"&&tmpRead("T4000045.TMP")=="pending");
    fs::remove(dir+"T4000045.TMP");
    // Exhaustion must not silently reuse a lower index or older completed batch.
    tmpWrite("S4009999.TMP","pending");
    storedSuite=writeSuiteReport(dir,body,r);
    qa15("S numbering exhausted",!storedSuite&&r.error==EEXIST&&tmpRead("S4009999.TMP")=="pending");
    tmpWrite("T4009999.TMP","pending");
    batch=sdBatch(dir,true,r,count);
    qa15("T numbering exhausted",!batch&&count==0&&r.error==ENOSPC&&tmpRead("T4009999.TMP")=="pending");
    printf("QA-15 DS: %u cases; %u unexpected results\n",qa15cases,qa15bad);
    assert(!qa15bad);
    puts("PASS SD-04: S before B, same-size Y prefix after B/R, missing S, clean pair");
    puts("PASS REV-01: newest S, exact T batch, gaps, swapped T, duplicate, footer, inconsistent stages and cleared summary");
}
