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
    fs::current_path(old);fs::remove_all(root);
    printf("PASS QA-20: %u RU/EN directory failure cases; no file returned, B/START/shutdown, fresh keys, screen toggle\n",faultChecks);
    printf("PASS actual file picker: %u RU/EN scripted cases, filtering, paging, cancel, screen toggle, shutdown and fresh L+A gate\n",checks);
}
