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
using namespace b2se;
namespace fs=std::filesystem;
enum class Fault {None,Short,Interrupt,Zero,NoSpace,Sync,Close,Damage,EarlyEnd,CloseRead};
static Fault fault;
static unsigned hits,closes;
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
    if(inject(Fault::EarlyEnd))return 0;
    if(inject(Fault::Short)&&n>13)n=13;
    auto r=__real_read(fd,p,n);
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
static std::string racePath;
extern "C" int __real_open(const char*,int,...);
extern "C" int __wrap_open(const char* path,int flags,...){
    if(!(flags&O_CREAT))return __real_open(path,flags);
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
static void pairs(const std::string& dir,const std::string& body){
    fs::create_directory(dir);
    std::map<std::string,std::string> old={
        {"B3250000.TXT",body+"old\nREPORT_END\n"},{"B3250001.TXT","cut"},
        {"B3250002.TMP",std::string("a\0b",3)},{"R3250003.TXT","old copy"},
        {"R3250004.TMP","busy"},{"S3259999.TXT",body}};
    for(auto& [name,value]:old)std::ofstream(dir+name,std::ios::binary)<<value;
    auto intact=[&](){
        for(auto& [name,value]:old)assert(readFile(dir+name)==value);
        size_t count=0;
        for(auto& entry:fs::directory_iterator(dir)){assert(entry.is_regular_file());++count;}
        assert(count==old.size());
    };
    Receipt r;
    racePath=dir+"B3250005.TXT";
    assert(writeNumbered(dir,body,r));
    assert(r.name=="B3250006.TXT"&&r.attempts==1&&!r.firstError&&!r.error);
    old["B3250005.TXT"]="other";
    old["B3250006.TXT"]=old["R3250006.TXT"]=body;
    intact();
    racePath=dir+"R3250007.TXT";
    assert(!writeNumbered(dir,body,r)&&r.error==EEXIST&&r.attempts==1);
    assert(!strcmp(r.stage,"backup R325"));
    old["B3250007.TXT"]=body;
    old["R3250007.TXT"]="other";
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
    Receipt receipt;
    fault=Fault::Zero;assert(!writeSuiteReport(dir,body,receipt));fault=Fault::None;
    assert(receipt.attempts==2&&receipt.error==EIO&&receipt.firstError==EIO);
    assert(fs::file_size(dir+"S3250000.TXT")==0&&fs::file_size(dir+"S3250001.TXT")==0);
    assert(writeSuiteReport(dir,body,receipt)&&receipt.name=="S3250002.TXT");
    pairs(dir+"pairs/",body);
    fs::remove_all(root);
    puts("PASS TXT storage: short I/O, EINTR, zero write, partial ENOSPC, fsync, both closes, damaged/short readback, retry bound, paired reservations, late collisions, exhausted numbering, no overwrites");
}
