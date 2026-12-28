#include "report_io.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <unistd.h>
using namespace b2se;
static int calls=0;
static bool fault(const char* path,const std::string& body,const char** stage,int* error){
    if(!calls++){std::ofstream(path).close();*stage="write";*error=EIO;return false;}
    return storeTxt(path,body,stage,error);
}
static std::string corruptPath;
static unsigned creates=0,rechecks=0;
static void sdProgress(const char* phase,uint32_t done,uint32_t total){
    assert(total==10&&done<=total);
    if(std::string(phase)=="SD CREATE"){
        if(done)assert(done==creates+1);
        creates=done;
        if(done==10&&!corruptPath.empty()){std::ofstream(corruptPath).close();}
    }else{
        assert(std::string(phase)=="SD VERIFY");
        if(done)assert(done==rechecks+1);
        rechecks=done;
    }
}
int main(){
    char root[]="/tmp/b311-XXXXXX";assert(mkdtemp(root));std::string dir=std::string(root)+"/";
    Receipt r;unsigned n;
    assert(!sdBatch(dir,false,r,n)&&n==0);
    assert(sdBatch(dir,true,r,n)&&n==10);
    assert(sdBatch(dir,false,r,n)&&n==10);
    std::ofstream(dir+"T3250007.TXT").close();
    assert(!sdBatch(dir,false,r,n)&&n==7&&r.error==EIO);
    assert(sdBatch(dir,true,r,n)&&n==10&&r.name=="T3250019.TXT");
    std::fstream f(dir+"T3250012.TXT",std::ios::in|std::ios::out);f.put('!');f.close();
    assert(!sdBatch(dir,false,r,n)&&n==2);
    assert(sdBatch(dir,true,r,n)&&n==10);
    std::filesystem::remove(dir+"T3250020.TXT");
    assert(!sdBatch(dir,false,r,n)&&n==0&&r.name=="T3250020.TXT");
    assert(sdBatch(dir,true,r,n)&&r.name=="T3250039.TXT");
    SessionTrace trace;trace.mode="suite_read";
    // Simulate SD becoming corrupt just after successful creation. The
    // independent recheck must fail, not claim success or allow a write.
    corruptPath=dir+"T3250040.TXT";
    assert(!sdSessionCheck(dir,trace,sdProgress)&&trace.sdAttempted&&!trace.sdPassed&&trace.sdCreated==10&&trace.sdVerified==0&&trace.sdError==EIO);
    corruptPath.clear();creates=rechecks=0;
    assert(sdSessionCheck(dir,trace,sdProgress)&&trace.sdPassed&&trace.sdCreated==10&&trace.sdVerified==10&&trace.sdFile=="T3250059.TXT"&&creates==10&&rechecks==10);
    Cart suiteCart;suiteCart.session=trace;
    suiteCart.session.stages="SESSION_REPORT=RUNNING\n";
    auto suiteBody=formatReport(suiteCart,nullptr);
    assert(suiteBody.find("SESSION_mode=suite_read")!=std::string::npos&&suiteBody.find("SESSION_SD_passed=1")!=std::string::npos&&suiteBody.find("SESSION_SD_rechecked=10")!=std::string::npos&&suiteBody.find("SESSION_REPORT=RUNNING")!=std::string::npos);
    assert(!sdSessionCheck(dir+"missing/",trace)&&trace.sdAttempted&&!trace.sdPassed&&trace.sdCreated==0&&trace.sdVerified==0);
    assert(rateKiB(8*MiB,4000)==2048&&rateKiB(1,0)==0);
    assert(etaSec(1,2,1200)==2&&etaSec(0,1,1000)==0&&etaSec(1,1,1000)==0&&etaSec(1,2,499)==0);
    assert(etaSec(1,0xffffffffu,0xffffffffu)==99999);
    std::string body=formatReport(Cart{},nullptr);
    assert(writeNumbered(dir,body,r,fault)&&r.firstError==EIO&&r.attempts==2&&r.name=="B3250001.TXT");
    assert(r.bytes==body.size()&&r.crc&&std::filesystem::file_size(dir+"B3250000.TXT")==0);
    assert(writeNumbered(dir,body,r)&&r.name=="B3250002.TXT");
    auto load=[&](std::string name){
        std::ifstream f(dir+name,std::ios::binary);assert(f);
        return std::string(std::istreambuf_iterator<char>(f),{});
    };
    assert(load("B3250002.TXT")==body&&load("R3250002.TXT")==body);
    std::ofstream(dir+"R3250002.TXT",std::ios::trunc).close();
    assert(load("B3250002.TXT")==body);
    std::ofstream(dir+"R3250003.TXT")<<"old";
    assert(writeNumbered(dir,body,r)&&r.name=="B3250004.TXT"&&load("R3250003.TXT")=="old");
    std::ofstream(dir+"R3250005.TMP")<<"reserved";
    assert(writeNumbered(dir,body,r)&&r.name=="B3250006.TXT"&&r.attempts==1);
    assert(!std::filesystem::exists(dir+"B3250005.TXT")&&load("R3250006.TXT")==body);
    assert(load("R3250005.TMP")=="reserved");
    assert(!writeNumbered(dir,"truncated",r)&&r.error==EINVAL);
    puts("PASS B/R duplicate, loss of last file, no overwrite and backup error");
    std::filesystem::remove_all(dir);
    puts("PASS SD: combined create/recheck and corruption gate, ten boundary sizes, empty file, changed byte, missing first, rates/ETA, new batch, bounded retry, exclusive names, footer");
}
