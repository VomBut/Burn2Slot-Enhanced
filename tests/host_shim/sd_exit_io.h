// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cerrno>
#include <cstring>
#include <string>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
// QA-17: fail only the final report directory scan, not the suite preflight.
enum class ReportDirFault {None,Open,Read,Close};
static ReportDirFault reportDirFault=ReportDirFault::None;
static DIR* reportDirStream=nullptr;
static unsigned reportDirHits=0,reportDirReads=0;
static bool watchExitIo=false;
static unsigned exitIoCalls=0,exitHandles=0;
// QA-05: close the actual selected input stream exactly once, then return
// a modeled close failure. TXT/report streams never match this injection.
static std::string sourceFaultPath;
static FILE* sourceFaultStream=nullptr;
static unsigned sourceFaultOpens=0,sourceFaultCloses=0;
static int sourceFaultErrno=EIO;
static void (*sourceFaultHook)()=nullptr;
// QA-17: inject one error at a specific real scan, including a partial read.
enum class DirectoryFault {None,Open,Read,Close};
static DirectoryFault directoryFault=DirectoryFault::None;
static unsigned directoryTarget=0,directorySeen=0,directoryHits=0,directoryReadCount=0;
static DIR* directoryHandle=nullptr;
static void beforeExitIo(){
    if(watchExitIo){assert(hostMounted&&unmountCalls==0);++exitIoCalls;}
}
static void opened(bool ok){if(watchExitIo&&ok)++exitHandles;}
static void closed(){if(watchExitIo){assert(exitHandles);--exitHandles;}}
extern "C" {
int __real_open(const char*,int,...);
int __real_close(int);
ssize_t __real_read(int,void*,size_t);
ssize_t __real_write(int,const void*,size_t);
int __real_fsync(int);
FILE* __real_fopen(const char*,const char*);
int __real_fclose(FILE*);
int __real_stat(const char*,struct stat*);
DIR* __real_opendir(const char*);
int __real_closedir(DIR*);
struct dirent* __real_readdir(DIR*);
int __real_chdir(const char*);
int __wrap_open(const char* p,int flags,...){
    beforeExitIo();int fd;
    if(flags&O_CREAT){
        va_list a;va_start(a,flags);int mode=va_arg(a,int);va_end(a);
        fd=__real_open(p,flags,mode);
    }else fd=__real_open(p,flags);
    opened(fd>=0);return fd;
}
int __wrap_close(int fd){beforeExitIo();closed();return __real_close(fd);}
ssize_t __wrap_read(int fd,void* p,size_t n){beforeExitIo();return __real_read(fd,p,n);}
ssize_t __wrap_write(int fd,const void* p,size_t n){beforeExitIo();return __real_write(fd,p,n);}
int __wrap_fsync(int fd){beforeExitIo();return __real_fsync(fd);}
FILE* __wrap_fopen(const char* p,const char* mode){
    beforeExitIo();auto* f=__real_fopen(p,mode);opened(f!=nullptr);
    if(f&&!sourceFaultPath.empty()&&sourceFaultPath==p&&!strcmp(mode,"rb")){
        assert(!sourceFaultStream);sourceFaultStream=f;++sourceFaultOpens;
    }
    return f;
}
int __wrap_fclose(FILE* f){
    beforeExitIo();closed();
    const bool inject=f==sourceFaultStream;
    if(inject){sourceFaultStream=nullptr;sourceFaultPath.clear();++sourceFaultCloses;}
    const int result=__real_fclose(f);
    if(!inject)return result;
    assert(result==0);if(sourceFaultHook)sourceFaultHook();
    errno=sourceFaultErrno;return EOF;
}
int __wrap_stat(const char* p,struct stat* st){beforeExitIo();return __real_stat(p,st);}
DIR* __wrap_opendir(const char* p){
    beforeExitIo();
    assert(directoryFault==DirectoryFault::None||reportDirFault==ReportDirFault::None);
    const bool inject=reportDirFault!=ReportDirFault::None&&
        !strcmp(reportStage,"start")&&!writing&&p==path("");
    if(inject&&reportDirFault==ReportDirFault::Open){
        reportDirFault=ReportDirFault::None;++reportDirHits;errno=EACCES;return nullptr;
    }
    const bool target=directoryFault!=DirectoryFault::None&&++directorySeen==directoryTarget;
    if(target&&directoryFault==DirectoryFault::Open){++directoryHits;errno=EIO;return nullptr;}
    auto* d=__real_opendir(p);opened(d!=nullptr);
    if(target){assert(d&&!directoryHandle);directoryHandle=d;directoryReadCount=0;}
    if(inject&&d){assert(!reportDirStream);reportDirStream=d;reportDirReads=0;}
    return d;
}
int __wrap_closedir(DIR* d){
    beforeExitIo();closed();
    const bool known=d==reportDirStream;
    const bool inject=known&&reportDirFault==ReportDirFault::Close;
    if(known)reportDirStream=nullptr;
    const bool target=d==directoryHandle;
    if(target)directoryHandle=nullptr;
    int rc=__real_closedir(d);
    if(inject){assert(!rc);reportDirFault=ReportDirFault::None;++reportDirHits;errno=EIO;return -1;}
    if(target&&directoryFault==DirectoryFault::Close){assert(!rc);++directoryHits;errno=EIO;return -1;}
    return rc;
}
struct dirent* __wrap_readdir(DIR* d){
    beforeExitIo();
    if(d==reportDirStream&&reportDirFault==ReportDirFault::Read&&++reportDirReads==2){
        reportDirFault=ReportDirFault::None;++reportDirHits;errno=EIO;return nullptr;
    }
    if(d==directoryHandle&&directoryFault==DirectoryFault::Read&&++directoryReadCount==3){
        ++directoryHits;errno=EIO;return nullptr;
    }
    return __real_readdir(d);
}
int __wrap_chdir(const char* p){beforeExitIo();return __real_chdir(p);}
}
