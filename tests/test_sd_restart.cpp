// SPDX-License-Identifier: GPL-3.0-or-later
// Host only. Capture the actual report writer's visible bytes at I/O boundaries.
// Python independently models which bytes survive a restart.
#include "report_io.h"
#include <algorithm>
#include <cassert>
#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <map>
#include <sys/stat.h>
#include <unistd.h>
using namespace b2se;
using std::string;
static const string dir="virtual:/", S="S5030002.TXT", B="B5030001.TXT", R="R5030001.TXT";
static std::map<string,string> files;
static string active, suite, review;
static bool writing;
static size_t cursor;
static constexpr int handle=17001;
static bool listing=false;
static unsigned scans=0;
static std::map<string,string>::const_iterator listed;
static dirent entry{};
static DIR* listingHandle(){return reinterpret_cast<DIR*>(&entry);}
static string key(const char* path){
    assert(!strncmp(path,dir.c_str(),dir.size()));
    return string(path+dir.size());
}
static void event(const char* action){
    const auto& data=files.at(active);
    const auto& expected=active==S?suite:review;
    assert(expected.compare(0,data.size(),data)==0);
    std::cout<<active[0]<<" "<<action<<" "<<data.size()<<"\n";
}
extern "C" {
DIR* __wrap_opendir(const char* path){
    assert(dir==path&&!listing&&active.empty());
    listing=true;++scans;listed=files.cbegin();return listingHandle();
}
dirent* __wrap_readdir(DIR* d){
    assert(d==listingHandle()&&listing&&active.empty());
    if(listed==files.cend())return nullptr;
    entry={};assert(listed->first.size()<sizeof(entry.d_name));
    memcpy(entry.d_name,listed->first.c_str(),listed->first.size()+1);++listed;
    return &entry;
}
int __wrap_closedir(DIR* d){
    assert(d==listingHandle()&&listing&&active.empty());
    listing=false;return 0;
}
int __wrap_stat(const char* path,struct stat* st){
    auto it=files.find(key(path));
    if(it==files.end()){errno=ENOENT;return -1;}
    *st={};st->st_size=it->second.size();return 0;
}
int __wrap_open(const char* path,int flags,...){
    assert(active.empty());
    active=key(path);cursor=0;writing=flags&O_CREAT;
    assert(active==S||active==B||active==R);
    if(writing){
        assert((flags&O_EXCL)&&(flags&O_WRONLY)&&!files.count(active));
        files[active]="";
    }else assert(flags==O_RDONLY&&files.count(active));
    event(writing?"create":"read-open");return handle;
}
ssize_t __wrap_write(int fd,const void* buf,size_t count){
    assert(fd==handle&&writing&&count);
    count=std::min<size_t>(512,count);
    files.at(active).append(static_cast<const char*>(buf),count);
    event("write");return count;
}
int __wrap_fsync(int fd){
    assert(fd==handle&&writing);event("sync");return 0;
}
ssize_t __wrap_read(int fd,void* buf,size_t count){
    assert(fd==handle&&!writing);
    const auto& data=files.at(active);
    count=std::min(count,data.size()-cursor);
    memcpy(buf,data.data()+cursor,count);cursor+=count;
    event("read");return count;
}
int __wrap_close(int fd){
    assert(fd==handle);
    if(!writing)assert(cursor==files.at(active).size());
    event(writing?"close":"read-close");active.clear();return 0;
}
}
static string load(const string& path){
    std::ifstream in(path,std::ios::binary);assert(in);
    return {std::istreambuf_iterator<char>(in),{}};
}
int main(int argc,char** argv){
    assert(argc==2);
    suite=load(string(argv[1])+"/"+S);
    review=load(string(argv[1])+"/"+B);
    const char* stage=nullptr;int error=0;
    assert(storeTxt((dir+S).c_str(),suite,&stage,&error));
    assert(active.empty()&&files.at(S)==suite);
    std::cout<<"S accepted "<<suite.size()<<"\n";
    // A cold start with a complete S. Reserve slot zero as in the fixture.
    files["B5030000.TXT"]="previous";
    SessionTrace prior{};
    prior.priorValid=true;prior.priorName=S;prior.priorBody=suite;
    Receipt out;
    assert(writeNumbered(dir,review,out,storeTxt,&prior));
    assert(active.empty()&&!listing&&scans==1&&out.name==B&&out.bytes==review.size());
    assert(files.at("B5030000.TXT")=="previous"&&files.at(S)==suite);
    assert(files.at(B)==review&&files.at(R)==review);
    std::cout<<"B accepted "<<out.bytes<<"\n";
}
