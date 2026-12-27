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
    assert(fs::file_size(dir+"S3180000.TXT")==0&&fs::file_size(dir+"S3180001.TXT")==0);
    assert(writeSuiteReport(dir,body,receipt)&&receipt.name=="S3180002.TXT");
    fs::remove_all(root);
    puts("PASS TXT storage: short I/O, EINTR, zero write, partial ENOSPC, fsync, both closes, damaged/short readback, retry bound, no overwrites");
}
