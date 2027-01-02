// SPDX-License-Identifier: GPL-3.0-or-later
// GNU ld wrappers affect only the host test binary. No DS hooks.
#include "report_io.h"
#include <unistd.h>
#include <cassert>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <cstdio>
#include <dirent.h>
using namespace b2se;
namespace fs=std::filesystem;
enum class Fault {None,Short,Interrupt,Zero,NoSpace,Sync,Close,Damage,EarlyEnd,CloseRead,EofInterrupt,EofError};
static Fault fault;
static unsigned hits,closes;
static size_t remaining;
static bool inject(Fault what){
    if(fault!=what)return false;
    ++hits;return true;
}
extern "C" {
ssize_t __real_write(int,const void*,size_t);
ssize_t __real_read(int,void*,size_t);
int __real_close(int);
int __real_fsync(int);
ssize_t __wrap_write(int fd,const void* p,size_t n){
    if(inject(Fault::Zero))return 0;
    if(inject(Fault::NoSpace)){
        if(hits==1)return __real_write(fd,p,3);
        errno=ENOSPC;return -1;
    }
    if(inject(Fault::Interrupt)&&hits==1){errno=EINTR;return -1;}
    if(inject(Fault::Short)&&n>7)n=7;
    return __real_write(fd,p,n);
}
ssize_t __wrap_read(int fd,void* p,size_t n){
    if(!remaining){
        if(inject(Fault::EofInterrupt)&&hits==1){errno=EINTR;return -1;}
        if(inject(Fault::EofError)){errno=ENODEV;return -1;}
    }
    if(inject(Fault::EarlyEnd))return 0;
    if(inject(Fault::Short)&&n>13)n=13;
    auto r=__real_read(fd,p,n);
    if(r>0&&size_t(r)<=remaining)remaining-=size_t(r);
    if(inject(Fault::Damage)&&r>0)static_cast<char*>(p)[r-1]^=1;
    return r;
}
int __wrap_fsync(int fd){
    if(inject(Fault::Sync)){errno=EIO;return -1;}
    return __real_fsync(fd);
}
int __wrap_close(int fd){
    int r=__real_close(fd);++closes;
    if((closes==1&&inject(Fault::Close))||(closes==2&&inject(Fault::CloseRead))){errno=EIO;return -1;}
    return r;
}
}
#include <fcntl.h>
#include <cstdarg>
#include <map>
static std::string racePath,appendPath;
extern "C" int __real_open(const char*,int,...);
extern "C" int __wrap_open(const char* path,int flags,...){
    if(!(flags&O_CREAT)){
        if(appendPath==path&&(flags&O_ACCMODE)==O_RDONLY){
            appendPath.clear();
            int fd=__real_open(path,O_WRONLY|O_APPEND);
            assert(fd>=0&&__real_write(fd,"X",1)==1&&__real_close(fd)==0);
        }
        return __real_open(path,flags);
    }
    va_list args;
    va_start(args,flags);
    int mode=va_arg(args,int);
    va_end(args);
    if(racePath==path){
        racePath.clear();
        int fd=__real_open(path,O_WRONLY|O_CREAT|O_EXCL,0600);
        assert(fd>=0&&__real_write(fd,"other",5)==5&&__real_close(fd)==0);
    }
    return __real_open(path,flags,mode);
}
static std::string readFile(const std::string& path){
    std::ifstream f(path,std::ios::binary);
    assert(f);
    return {std::istreambuf_iterator<char>(f),{}};
}
static unsigned calls;
static int injected;
static bool refuse(const char*,const std::string&,const char** stage,int* error){
    *stage="injected";
    *error=++calls==1?EEXIST:injected;
    return false;
}
enum class DirFault {None,Open,Read,Close};
static DirFault dirFault=DirFault::None;
static unsigned dirOpens,dirReads,dirCloses,storeCalls;
extern "C" {
DIR* __real_opendir(const char*);
dirent* __real_readdir(DIR*);
int __real_closedir(DIR*);
DIR* __wrap_opendir(const char* p){
    ++dirOpens;
    if(dirFault==DirFault::Open){errno=EACCES;return nullptr;}
    return __real_opendir(p);
}
dirent* __wrap_readdir(DIR* d){
    ++dirReads;
    if(dirFault==DirFault::Read&&dirReads==3){errno=EIO;return nullptr;}
    return __real_readdir(d);
}
int __wrap_closedir(DIR* d){
    ++dirCloses;int rc=__real_closedir(d);
    if(dirFault==DirFault::Close){errno=EIO;return -1;}
    return rc;
}
}
static bool countedStore(const char* p,const std::string& b,const char** stage,int* error){
    ++storeCalls;return storeTxt(p,b,stage,error);
}

static void pairs(const std::string& dir,const std::string& body){
    fs::create_directory(dir);
    std::map<std::string,std::string> old={
        {"B6090000.TXT",body+"old\nREPORT_END\n"},{"B6090001.TXT","cut"},
        {"B6090002.TMP",std::string("a\0b",3)},{"R6090003.TXT","old copy"},
        {"R6090004.TMP","busy"},{"S6099999.TXT",body}};
    for(auto& [name,value]:old)std::ofstream(dir+name,std::ios::binary)<<value;
    auto intact=[&](){
        for(auto& [name,value]:old)assert(readFile(dir+name)==value);
        size_t count=0;
        for(auto& entry:fs::directory_iterator(dir)){assert(entry.is_regular_file());++count;}
        assert(count==old.size());
    };
    Receipt r;
    racePath=dir+"B6090005.TXT";
    assert(writeNumbered(dir,body,r));
    assert(r.name=="B6090006.TXT"&&r.attempts==1&&!r.firstError&&!r.error);
    old["B6090005.TXT"]="other";
    old["B6090006.TXT"]=old["R6090006.TXT"]=body;
    intact();
    racePath=dir+"R6090007.TXT";
    assert(!writeNumbered(dir,body,r)&&r.error==EEXIST&&r.attempts==1);
    assert(!strcmp(r.stage,"backup R609"));
    old["B6090007.TXT"]=body;
    old["R6090007.TXT"]="other";
    intact();
    assert(!writeSuiteReport(dir,body,r)&&!r.attempts&&r.error==EEXIST);
    assert(!strcmp(r.stage,"no free name"));
    intact();
    for(int error:{EIO,ENOSPC,EROFS}){
        calls=0;injected=error;
        assert(!writeNumbered(dir,body,r,refuse));
        assert(r.firstError==error&&r.error==error&&r.attempts==(error==EIO?2:1));
        assert(calls==1u+r.attempts);
        intact();
    }
}
static void qa16(const std::string& root,const std::string& body){
    unsigned cases=0,bad=0;
    auto check=[&](const char* label,std::map<std::string,std::string> old,int next,DirFault fail=DirFault::None){
        const auto path=root+"qa16-"+std::to_string(cases)+"/";
        fs::create_directory(path);
        for(const auto& [name,data]:old)std::ofstream(path+name,std::ios::binary)<<data;
        dirOpens=dirReads=dirCloses=storeCalls=0;
        dirFault=fail;
        Receipt r;
        bool saved=writeNumbered(path,body,r,countedStore);
        dirFault=DirFault::None;
        auto expected=old;
        bool ok=false;
        if(next>=0){
            char name[24];snprintf(name,sizeof name,"B609%04d.TXT",next);
            ok=saved&&r.name==name&&r.attempts==1&&storeCalls==2&&!r.error&&dirOpens==1&&dirCloses==1;
            expected[name]=body;name[0]='R';expected[name]=body;
        }else if(fail!=DirFault::None){
            ok=!saved&&!r.attempts&&!storeCalls&&r.name.empty()&&!strcmp(r.stage,"report directory")&&
                r.error==(fail==DirFault::Open?EACCES:EIO)&&dirOpens==1&&dirCloses==(fail==DirFault::Open?0u:1u);
        }else{
            ok=!saved&&!r.attempts&&!storeCalls&&r.error==EEXIST&&!strcmp(r.stage,"no free name")&&dirOpens==1&&dirCloses==1;
        }
        std::map<std::string,std::string> actual;
        for(const auto& e:fs::directory_iterator(path))
            actual[e.path().filename().string()]=readFile(e.path().string());
        ok=ok&&actual==expected;
        printf("QA-16 %s: %s (name=%s, attempts=%u, store=%u, scan=%u/%u/%u, err=%d)\n",
               label,ok?"OK":"BUG",r.name.c_str(),r.attempts,storeCalls,dirOpens,dirReads,dirCloses,r.error);
        ++cases;if(!ok)++bad;
    };
    check("empty",{},0);
    check("higher B TXT",{{"B6090007.TXT","older"}},8);
    check("higher R TXT",{{"R6090009.TXT","older"}},10);
    check("higher B TMP",{{"B6090020.TMP","pending"}},21);
    check("higher R TMP",{{"R6090008.TMP","pending"}},9);
    check("lowercase reservations",{{"b6090012.tmp","pending"},{"r6090015.txt","older"}},16);
    check("missing low pair",{{"B6090002.TXT","old"},{"R6090002.TXT","old"},{"B6090004.TXT","new"},{"R6090004.TXT","new"}},5);
    check("partial/empty highest",{{"B6090010.TXT",""},{"R6090005.TXT","cut"}},11);
    check("foreign names ignored",{{"S6099999.TXT","a"},{"T6099999.TMP","t"},{"B3509999.TXT","foreign"},
          {"B6099999.BAK","bak"},{"R60999Z9.TXT","bad"},{"B60912345.TXT","long"}},0);
    check("last available",{{"R6099998.TMP","pending"}},9999);
    check("B exhaustion",{{"B6099999.TXT","full"}},-1);
    check("R exhaustion",{{"R6099999.TXT","full"}},-1);
    check("B TMP exhaustion",{{"B6099999.TMP","pending"}},-1);
    check("R TMP exhaustion",{{"R6099999.TMP","pending"}},-1);
    const std::map<std::string,std::string> reserved={{"B6090008.TXT","earlier"},{"R6090009.TMP","pending"}};
    check("directory open fault",reserved,-1,DirFault::Open);
    check("directory partial read fault",reserved,-1,DirFault::Read);
    check("directory close fault",reserved,-1,DirFault::Close);
    printf("QA-16 B/R: %u cases; %u unexpected results\n",cases,bad);
    assert(!bad);
}

int main(){
    char root[]="/tmp/b2s-fault-XXXXXX";assert(mkdtemp(root));
    std::string dir=std::string(root)+"/",body=std::string(3017,'Z')+"\nREPORT_END\n";
    auto check=[&](Fault kind,const char* expected,int err){
        auto path=dir+std::to_string(int(kind))+".TXT";
        const char* stage=nullptr;int code=0;
        hits=closes=0;fault=kind;
        bool ok=storeTxt(path.c_str(),body,&stage,&code);
        fault=Fault::None;
        assert(hits&&ok==(err==0)&&code==err&&!strcmp(stage,expected));
        auto size=fs::file_size(path);assert(size==(kind==Fault::Zero?0:kind==Fault::NoSpace?3:body.size()));
        assert(!storeTxt(path.c_str(),body,&stage,&code)&&code==EEXIST&&fs::file_size(path)==size);
    };
    check(Fault::Short,"verified",0);check(Fault::Interrupt,"verified",0);
    check(Fault::Zero,"write TXT",EIO);check(Fault::NoSpace,"write TXT",ENOSPC);
    check(Fault::Sync,"fsync TXT",EIO);check(Fault::Close,"close TXT",EIO);
    for(auto kind:{Fault::Damage,Fault::EarlyEnd,Fault::CloseRead})check(kind,"readback TXT",EIO);
    {
        auto path=dir+"append.TXT";
        appendPath=path;
        const char* stage=nullptr;int code=0;
        bool ok=storeTxt(path.c_str(),body,&stage,&code);
        printf("QA-24 append after stat: expected=%zu actual=%zu pass=%d err=%d\n",body.size(),fs::file_size(path),ok,code);
        fflush(stdout);
        assert(appendPath.empty()&&readFile(path)==body+"X"&&!ok&&code==EIO&&!strcmp(stage,"readback TXT"));
        for(auto kind:{Fault::EofInterrupt,Fault::EofError}){
            hits=closes=0;remaining=body.size();fault=kind;
            path=dir+std::to_string(int(kind))+".TXT";
            ok=storeTxt(path.c_str(),body,&stage,&code);
            fault=Fault::None;
            printf("QA-24 EOF %s: pass=%d err=%d calls=%u\n",kind==Fault::EofInterrupt?"EINTR":"ENODEV",ok,code,hits);
            fflush(stdout);
            assert(readFile(path)==body&&closes==2);
            if(kind==Fault::EofInterrupt)assert(ok&&code==0&&hits==2&&!strcmp(stage,"verified"));
            else assert(!ok&&code==ENODEV&&hits==1&&!strcmp(stage,"readback TXT"));
        }
    }
    Receipt receipt;
    fault=Fault::Zero;assert(!writeSuiteReport(dir,body,receipt));fault=Fault::None;
    assert(receipt.attempts==2&&receipt.error==EIO&&receipt.firstError==EIO);
    assert(fs::file_size(dir+"S6090000.TXT")==0&&fs::file_size(dir+"S6090001.TXT")==0);
    assert(writeSuiteReport(dir,body,receipt)&&receipt.name=="S6090002.TXT");
    pairs(dir+"pairs/",body);
    qa16(dir,body);
    fs::remove_all(root);
    puts("PASS TXT storage: short I/O, EINTR, zero write, partial ENOSPC, fsync, both closes, damaged/short readback, retry bound, paired reservations, late collisions, exhausted numbering, no overwrites");
}
