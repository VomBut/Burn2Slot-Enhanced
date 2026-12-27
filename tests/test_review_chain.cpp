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
        assert(sdSessionCheck(dir,c.session));
        c.session.stages="SESSION_checks=PASS\nSESSION_FILE_READ=PASS\nSESSION_READBACK=PASS\n";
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
    suite(1,"S3220000.TXT");
    valid("S3220000.TXT","T3220009.TXT",1);
    // A gap in S numbering is legal. Newer unrelated T files must be ignored.
    std::ofstream(dir+"S3220001.TMP")<<"busy";
    auto body=suite(2,"S3220002.TXT");
    Receipt r;unsigned count=0;
    assert(sdBatch(dir,true,r,count)&&count==10);
    auto good=[&](){valid("S3220002.TXT","T3220019.TXT",2);};
    good();
    auto broken=[&](int code){
        assert(!reviewSuite(dir,t)&&!t.sdPassed&&t.priorValid&&t.sdVerified==3);
        assert(t.priorName=="S3220002.TXT"&&t.sdFile=="T3220013.TXT");
        assert(!strcmp(t.sdStage,"previous test file")&&t.sdError==code);
    };
    auto file=dir+"T3220013.TXT";
    fs::rename(file,file+".bak");
    broken(ENOENT);
    fs::copy_file(dir+"T3220003.TXT",file);
    broken(EIO);
    fs::remove(file);
    fs::rename(file+".bak",file);
    auto rejected=[&](const std::string& text,const char* stage,int code){
        auto save=[&](const std::string& s){
            std::ofstream out(dir+"S3220002.TXT",std::ios::binary);
            out<<s;out.close();assert(out);
        };
        good();t.priorMatched=true;
        save(text);
        assert(!reviewSuite(dir,t)&&t.priorName=="S3220002.TXT");
        assert(!strcmp(t.sdStage,stage)&&t.sdError==code);
        assert(!t.sdPassed&&!t.sdVerified&&!t.priorValid&&!t.priorMatched);
        assert(t.priorSummary.empty()&&t.sdFile.empty()&&!t.priorBytes&&!t.priorCrc);
        save(body);
    };
    rejected(body+"extra","previous CRC/footer",EIO);
    rejected(change(body,"SESSION_checks","PASS\nSESSION_checks=PASS"),"previous incomplete",EINVAL);
    rejected(change(body,"SESSION_SD_error","5"),"inconsistent stages",EINVAL);
    rejected(change(body,"SESSION_SD_attempted","0"),"inconsistent stages",EINVAL);
    rejected(change(body,"SESSION_SD_stage","create"),"inconsistent stages",EINVAL);
    rejected(change(body,"READBACK_attempted","0"),"inconsistent stages",EINVAL);
    rejected(change(body,"READBACK_first_bad","00000001"),"inconsistent stages",EINVAL);
    rejected(change(body,"SESSION_SD_last","T3220018.TXT"),"bad batch ID",EINVAL);
    rejected(change(body,"ROM_crc","invalid"),"previous incomplete",EINVAL);
    good();
    puts("PASS REV-01: newest S, exact T batch, gaps, swapped T, duplicate, footer, inconsistent stages and cleared summary");
}
