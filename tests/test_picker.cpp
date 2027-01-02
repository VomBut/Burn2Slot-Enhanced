// SPDX-License-Identifier: GPL-3.0-or-later
// Link the actual file picker; only DS input and drawing are simulated.
#include <nds.h>
#include "file_browse.h"
#include "util.h"
#include <cassert>
#include <cerrno>
#include <cstring>
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <unistd.h>
#include <dirent.h>

namespace fs = std::filesystem;
struct Frame { unsigned down, repeat, held; bool shutdown=false; };
static std::vector<Frame> frames;
static Frame current{};
static size_t nextFrame;
static unsigned switches, checks;
static bool ru;
static std::string output;
static const char* chdirFaultPath=nullptr;
static int chdirFaultError;
static unsigned chdirCalls, chdirFailures, faultChecks;
extern "C" int __real_chdir(const char*);
extern "C" int __wrap_chdir(const char* path){
    if(chdirFaultPath){
        ++chdirCalls;
        if(!chdirFailures&&!strcmp(path,chdirFaultPath)){
            ++chdirFailures;
            errno=chdirFaultError;
            return -1;
        }
    }
    return __real_chdir(path);
}
// Directory I/O fault injection on one scan only. A real DIR is closed
// even when the wrapper reports a synthetic close error.
enum class ListFault { None, Read, Open, Close, ReadAndClose, Empty, OpenNoErrno, CloseNoErrno };
static ListFault listFault=ListFault::None;
static DIR* faultHandle=nullptr;
static unsigned targetScan, scans, listingReads, listingCloses, listingFaultChecks, eofChecks;
static int listError;
extern "C" DIR* __real_opendir(const char*);
extern "C" struct dirent* __real_readdir(DIR*);
extern "C" int __real_closedir(DIR*);
extern "C" DIR* __wrap_opendir(const char* path){
    if(listFault==ListFault::None)return __real_opendir(path);
    if(++scans!=targetScan)return __real_opendir(path);
    if(listFault==ListFault::Open||listFault==ListFault::OpenNoErrno){
        errno=listFault==ListFault::OpenNoErrno?0:listError;
        return nullptr;
    }
    faultHandle=__real_opendir(path);
    assert(faultHandle);
    // A successful open can leave errno from an earlier operation.
    if(listFault==ListFault::Empty)errno=EACCES;
    return faultHandle;
}
extern "C" struct dirent* __wrap_readdir(DIR* handle){
    if(handle!=faultHandle||listFault==ListFault::None)return __real_readdir(handle);
    ++listingReads;
    if(listFault==ListFault::Empty){
        assert(errno==0); // normal EOF must not inherit stale errno
        return nullptr;
    }
    if(listFault==ListFault::Read||listFault==ListFault::ReadAndClose){
        static struct dirent entry{};
        if(listingReads<=2){
            strcpy(entry.d_name,listingReads==1?"..":"old.gba");
            return &entry;
        }
        errno=listError;
        return nullptr;
    }
    return __real_readdir(handle);
}
extern "C" int __wrap_closedir(DIR* handle){
    bool targeted=listFault!=ListFault::None&&handle==faultHandle;
    int result=__real_closedir(handle);
    if(!targeted)return result;
    faultHandle=nullptr;
    ++listingCloses;
    assert(result==0);
    if(listFault==ListFault::Close||listFault==ListFault::ReadAndClose||listFault==ListFault::CloseNoErrno){
        errno=listFault==ListFault::ReadAndClose?(listError==EIO?EACCES:EIO):
            listFault==ListFault::CloseNoErrno?0:listError;
        return -1;
    }
    return result;
}
void scanKeys() {
    // A bug that hangs or ignores cancel fails rather than looping forever.
    assert(nextFrame < frames.size());
    current=frames[nextFrame++];
}
unsigned keysDown(){return current.down;}
unsigned keysDownRepeat(){return current.repeat;}
unsigned keysHeld(){return current.held;}
void swiWaitForVBlank(){}
bool pmMainLoop(){return !current.shutdown;}
void toggleScreens(){++switches;}
const char* tr(const char* a,const char* b){return ru?a:b;}
int printBottom(const char* format,...){
    char buf[1024];
    va_list args;va_start(args,format);
    int n=vsnprintf(buf,sizeof(buf),format,args);va_end(args);
    assert(n>=0&&n<int(sizeof(buf)));
    output+=buf;
    return n;
}
static Frame tap(unsigned k){return {k,k,k};}
static void check(const fs::path& start, bool destructive,
                  std::initializer_list<Frame> input,
                  const std::string& expected, unsigned expectedSwitches=0){
    fs::current_path(start);
    frames.assign(input); nextFrame=switches=0; current={}; output.clear();
    const auto selected=browseForFile({".gba"},1024,false,destructive);
    assert(selected==expected && nextFrame==frames.size());
    assert(switches==expectedSwitches);
    ++checks;
}
// A directory can disappear/become inaccessible between listing and chdir.
// Keep a viable ROM in the old directory; a silent navigation failure must
// never let that ROM be returned as the result of this picker invocation.
static void checkDirectoryFault(const fs::path& dir,bool destructive,unsigned direction,
                                int error,unsigned exitKind){
    fs::current_path(dir);
    frames.clear();
    frames.push_back({});
    if(direction==0)frames.push_back(tap(KEY_DOWN)); // index 1 = child
    frames.push_back(tap(direction==2?KEY_B:KEY_A)); // child / parent A / parent B
    // The old picker resets the cursor on failure and would select old.gba.
    frames.push_back(tap(KEY_DOWN));
    frames.push_back(tap(KEY_DOWN));
    frames.push_back(tap(KEY_A|KEY_L));
    // A held B repeat must not dismiss the error (fresh confirmation only).
    frames.push_back({0,KEY_B,KEY_B});
    frames.push_back(tap(KEY_SELECT));
    if(exitKind==2)frames.push_back({0,0,0,true});
    else frames.push_back(tap(exitKind==0?KEY_B:KEY_START));
    nextFrame=switches=0;current={};output.clear();
    chdirFaultPath=direction==0?"child":"..";
    chdirFaultError=error;chdirCalls=chdirFailures=0;
    const auto selected=browseForFile({".gba"},1024,false,destructive);
    chdirFaultPath=nullptr;
    if(!selected.empty())fprintf(stderr,"QA-20 FAIL: chdir failed but returned %s\n",selected.c_str());
    assert(selected.empty()&&nextFrame==frames.size());
    assert(chdirFailures==1&&chdirCalls==1&&fs::current_path()==dir);
    assert(switches==1);
    const auto message=output.find(ru?"Ошибка смены папки":"Folder change failed");
    assert(message!=std::string::npos);
    assert(output.find("SD errno: "+std::to_string(error),message)!=std::string::npos);
    assert(output.find(ru?"Выбор отменён":"Selection cancelled",message)!=std::string::npos);
    assert(output.find("old.gba",message)==std::string::npos);
    ++faultChecks;
}
static void checkListingFault(const fs::path& dir,bool destructive,unsigned direction,
                              ListFault fault,int error,unsigned exitKind){
    fs::current_path(dir);
    frames.clear();
    if(direction==1){
        frames.push_back(tap(KEY_DOWN)); // child
        frames.push_back(tap(KEY_A));
    }else if(direction==2)frames.push_back(tap(KEY_B));
    // A partial scan with '..' and old.gba would allow this selection.
    frames.push_back(tap(KEY_DOWN));
    frames.push_back(tap(KEY_A|KEY_L));
    frames.push_back({0,KEY_B,KEY_B});
    frames.push_back(tap(KEY_SELECT));
    if(exitKind==2)frames.push_back({0,0,0,true});
    else frames.push_back(tap(exitKind==0?KEY_B:KEY_START));
    nextFrame=switches=0;current={};output.clear();
    listFault=fault;listError=error;targetScan=direction==0?1:2;
    scans=listingReads=listingCloses=0;faultHandle=nullptr;
    const auto selected=browseForFile({".gba"},1024,false,destructive);
    listFault=ListFault::None;
    if(!selected.empty())fprintf(stderr,"QA-22 FAIL: incomplete listing returned %s\n",selected.c_str());
    assert(selected.empty()&&nextFrame==frames.size());
    assert(scans==targetScan&&faultHandle==nullptr);
    bool openFailed=fault==ListFault::Open||fault==ListFault::OpenNoErrno;
    assert(listingCloses==(openFailed?0u:1u));
    if(fault==ListFault::Read||fault==ListFault::ReadAndClose)assert(listingReads==3);
    assert(switches==1);
    auto msg=output.find(ru?"Ошибка чтения папки":"Folder read failed");
    assert(msg!=std::string::npos);
    int expected=(fault==ListFault::OpenNoErrno||fault==ListFault::CloseNoErrno)?EIO:error;
    assert(output.find("SD errno: "+std::to_string(expected),msg)!=std::string::npos);
    assert(output.find(ru?"Выбор отменён":"Selection cancelled",msg)!=std::string::npos);
    assert(output.find("old.gba",msg)==std::string::npos);
    ++listingFaultChecks;
}
static void checkEmptyListing(const fs::path& dir,bool destructive){
    listFault=ListFault::Empty;targetScan=1;scans=listingReads=listingCloses=0;faultHandle=nullptr;
    check(dir,destructive,{tap(KEY_SELECT),tap(KEY_A|KEY_L),tap(KEY_START)},"",1);
    listFault=ListFault::None;
    assert(scans==1&&listingReads==1&&listingCloses==1&&faultHandle==nullptr);
    assert(output.find("SD errno:")==std::string::npos);
    ++eofChecks;
}
int main(){
    char tmp[]="/tmp/b2s-picker-XXXXXX";
    assert(mkdtemp(tmp));
    const auto old=fs::current_path(), root=fs::path(tmp);
    fs::create_directory(root/"games");
    fs::create_directory(root/"empty");
    std::ofstream(root/"games"/"A.GBA")<<std::string(512,'a');
    std::ofstream(root/"games"/"b.gba")<<std::string(2048,'b');
    std::ofstream(root/"games"/"ignore.txt")<<"x";
    std::ofstream(root/"games"/".hidden.gba")<<"x";
    const auto dir=root/"games";
    const auto a=(dir/"A.GBA").string(), b=(dir/"b.gba").string();
    for(bool lang:{false,true}){
        ru=lang;
        // Raw frames: the menu press (even if seen as down), held A and
        // its repeats must not open ".." or select a file after moving.
        for(bool write:{false,true}){
            const unsigned chord=KEY_A|(write?unsigned(KEY_L):0u);
            check(dir,write,{tap(chord),{0,0,chord},{0,chord,chord},
                {KEY_DOWN,KEY_DOWN,KEY_DOWN|chord},{0,chord,chord},{},tap(chord)},a);
            check(dir,write,{{},tap(KEY_DOWN),{0,chord,chord},tap(KEY_START)},"");
            check(dir,write,{{},tap(KEY_DOWN),{KEY_A,chord,chord|KEY_DOWN},
                {},tap(chord)},a);
            check(root,write,{{},tap(KEY_DOWN),tap(KEY_DOWN),tap(KEY_A),
                {0,KEY_A,KEY_A},{},tap(KEY_DOWN),tap(chord)},a);
        }
        // L carried from the menu must also be released before confirming.
        check(dir,true,{tap(KEY_L|KEY_A),{KEY_DOWN,KEY_DOWN,KEY_DOWN|KEY_L},
            {KEY_A,KEY_A,KEY_A|KEY_L},{},tap(KEY_L),{KEY_A,KEY_A,KEY_A|KEY_L}},a);
        auto quick=[&](std::initializer_list<Frame> input,const std::string& expected){
            fs::current_path(dir);
            frames.assign(input); nextFrame=switches=0; current={}; output.clear();
            auto intent=b2se::QuickChoice::Direct; // stale output must be cleared
            const auto selected=browseForFile({".gba"},1024,false,true,&intent);
            assert(selected==expected && nextFrame==frames.size());
            assert(intent==(expected.empty()?b2se::QuickChoice::None:b2se::QuickChoice::Direct));
            assert(output.find(ru?"L+A: запись без копии":"L+A: write without backup")!=std::string::npos);
            assert(output.find(ru?"Игра и SAVE":"Game and SAVE")!=std::string::npos);
            ++checks;
        };
        const auto direct=tap(KEY_L|KEY_A),exitPicker=tap(KEY_START);
        quick({tap(KEY_DOWN),{},tap(KEY_A),{KEY_L,KEY_L,KEY_A|KEY_L},exitPicker},"");
        assert(output.find(ru?"СТОП":"STOP")!=std::string::npos);
        quick({tap(KEY_DOWN),{},direct},a);
        quick({tap(KEY_UP),{},tap(KEY_L),{KEY_A,KEY_A,KEY_L|KEY_A}},b);
        quick({tap(KEY_DOWN),direct,exitPicker},"");
        quick({tap(KEY_DOWN|KEY_L),tap(KEY_L),direct,exitPicker},"");
        quick({tap(KEY_DOWN),{},tap(KEY_L|KEY_A|KEY_R),exitPicker},"");
        quick({tap(KEY_DOWN),{},tap(KEY_L|KEY_A|KEY_SELECT),direct,exitPicker},"");
        quick({tap(KEY_DOWN),{},tap(KEY_R),direct,exitPicker},"");
        quick({tap(KEY_DOWN),{},{0,KEY_A,KEY_L|KEY_A},exitPicker},"");
        quick({tap(KEY_DOWN),{},tap(KEY_A),{},tap(KEY_DOWN),{},direct},b);
        quick({tap(KEY_DOWN),{},tap(KEY_L|KEY_A|KEY_START)},"");
        check(dir,true,{tap(KEY_DOWN),{},tap(KEY_A|KEY_L|KEY_R),tap(KEY_START)},"");
        // Parent first, case-insensitive GBA filtering, ordering and wrap.
        check(dir,false,{tap(KEY_DOWN),tap(KEY_A)},a);
        assert(output.find("A.GBA")!=std::string::npos);
        assert(output.find("b.gba")!=std::string::npos);
        assert(output.find("ignore.txt")==std::string::npos);
        assert(output.find(".hidden.gba")==std::string::npos);
        assert(output.find("1K +")!=std::string::npos);
        assert(output.find("2K -")!=std::string::npos);
        check(dir,false,{tap(KEY_UP),tap(KEY_A)},b);
        check(dir,false,{tap(KEY_DOWN),tap(KEY_DOWN),tap(KEY_DOWN),tap(KEY_DOWN),tap(KEY_A)},a);
        check(root,false,{tap(KEY_DOWN),tap(KEY_DOWN),tap(KEY_A),tap(KEY_DOWN),tap(KEY_A)},a);
        check(dir,false,{tap(KEY_B),tap(KEY_DOWN),tap(KEY_DOWN),tap(KEY_A),tap(KEY_DOWN),tap(KEY_A)},a);
        check(root/"empty",false,{tap(KEY_START)},"");
        check(dir,false,{tap(KEY_DOWN),tap(KEY_A|KEY_START)},"");
        check(dir,false,{tap(KEY_SELECT),tap(KEY_DOWN),tap(KEY_A)},a,1);

        // All destructive file choices need a fresh A, held L, and no navigation.
        // This tests the actual UI path, not only confirmedFile() in isolation.
        check(dir,true,{tap(KEY_DOWN),tap(KEY_A),tap(KEY_START)},"");
        check(dir,true,{tap(KEY_DOWN),{0,KEY_A,KEY_A|KEY_L},tap(KEY_START)},"");
        check(dir,true,{tap(KEY_DOWN),{KEY_A,KEY_A,KEY_A|KEY_R},tap(KEY_START)},"");
        check(dir,true,{tap(KEY_DOWN),{KEY_A,KEY_A,KEY_A|KEY_L}},a);
        check(dir,true,{tap(KEY_DOWN),tap(KEY_A|KEY_L)},a);
        check(dir,true,{tap(KEY_DOWN),tap(KEY_A|KEY_L|KEY_START)},"");
        check(dir,true,{tap(KEY_DOWN),tap(KEY_A|KEY_L|KEY_SELECT),tap(KEY_START)},"",1);
        check(dir,true,{tap(KEY_DOWN),tap(KEY_DOWN|KEY_A|KEY_L),tap(KEY_START)},"");
        check(dir,true,{tap(KEY_DOWN),tap(KEY_A|KEY_B|KEY_L),tap(KEY_START)},"");
        check(dir,true,{{0,0,0,true}},"");
        check(root,true,{tap(KEY_DOWN),tap(KEY_DOWN),tap(KEY_A),tap(KEY_DOWN),tap(KEY_A|KEY_L)},a);
        // Repeat navigation, paging and the 13-row destructive viewport.
        const auto many=root/"many";fs::create_directory(many);
        for(unsigned i=0;i<24;++i){
            char name[32];snprintf(name,sizeof(name),"rom%02u.gba",i);
            std::ofstream(many/name)<<"x";
        }
        check(many,true,{tap(KEY_RIGHT),{0,KEY_RIGHT,KEY_RIGHT},tap(KEY_A|KEY_L)},(many/"rom15.gba").string());
        check(many,true,{tap(KEY_UP),tap(KEY_A|KEY_L)},(many/"rom23.gba").string());
        fs::remove_all(many);
    }
    const auto faultDir=root/"faults";
    fs::create_directories(faultDir/"child");
    std::ofstream(faultDir/"old.gba")<<std::string(512,'z');
    for(bool lang:{false,true}){
        ru=lang;
        for(bool destructive:{false,true})
            for(unsigned direction=0;direction<3;++direction)
                for(int error:{EACCES,EIO})
                    for(unsigned exitKind=0;exitKind<3;++exitKind)
                        checkDirectoryFault(faultDir,destructive,direction,error,exitKind);
    }
    // Each possible scan target has a real, selectable ROM.
    std::ofstream(faultDir/"child"/"old.gba")<<std::string(512,'z');
    std::ofstream(root/"old.gba")<<std::string(512,'z');
    for(bool lang:{false,true}){
        ru=lang;
        for(bool destructive:{false,true}){
            for(unsigned direction=0;direction<3;++direction)
                for(auto fault:{ListFault::Read,ListFault::Open,ListFault::Close,ListFault::ReadAndClose,
                                ListFault::OpenNoErrno,ListFault::CloseNoErrno})
                    for(int error:{EACCES,EIO})
                        for(unsigned exitKind=0;exitKind<3;++exitKind)
                            checkListingFault(faultDir,destructive,direction,fault,error,exitKind);
            checkEmptyListing(faultDir,destructive);
        }
    }
    fs::current_path(old);fs::remove_all(root);
    printf("PASS QA-22: %u directory I/O fault checks and %u empty EOF controls\n",listingFaultChecks,eofChecks);
    printf("PASS QA-20: %u RU/EN directory failure cases; no file returned, B/START/shutdown, fresh keys, screen toggle\n",faultChecks);
    printf("PASS actual file picker: %u RU/EN scripted cases, filtering, paging, cancel, screen toggle, shutdown and fresh L+A gate\n",checks);
}
