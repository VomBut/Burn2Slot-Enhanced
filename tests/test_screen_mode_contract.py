#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Host test of the current SELECT contract using actual UI and video code.

Models libnds video routing and key snapshots, not LCD hardware, backlight,
VBlank timing or actual DS input. No real cartridge or ROM is used.
"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
# Queries are non-consuming during a scan (important for the actual picker).
NDS = r'''
#pragma once
#include <cstdint>
#include <cstdio>
#include <cassert>
using u32 = uint32_t;
enum : unsigned {
    KEY_A=1, KEY_B=2, KEY_SELECT=4, KEY_START=8, KEY_UP=16, KEY_DOWN=32,
    KEY_LEFT=64, KEY_RIGHT=128, KEY_L=256, KEY_R=512, KEY_X=1024, KEY_Y=2048
};
void scanKeys();
unsigned keysDown();
unsigned keysDownRepeat();
unsigned keysHeld();
inline void swiWaitForVBlank(){}
inline bool pmMainLoop(){return true;}
inline unsigned cartCloseCalls=0;
inline void gbacartClose(){++cartCloseCalls;}
inline uint64_t tickGetCount(){static uint64_t n=0;return ++n;}
constexpr unsigned TICK_FREQ=1000;
constexpr int SoundFormat_8Bit=1;
inline void DC_FlushRange(const void*,unsigned){}
inline int soundPlaySample(const void*,int,unsigned,unsigned,unsigned,unsigned,bool,unsigned){return 0;}

enum {MODE_5_2D, VRAM_A_MAIN_BG, VRAM_C_SUB_BG, BgType_Bmp16, BgSize_B16_256x256};
inline bool mainOnTop=false, shown[2]={false,false};
inline uint16_t gfx[2][256*256], BG_PALETTE[256], BG_PALETTE_SUB[256];
inline void lcdMainOnTop(){mainOnTop=true;}
inline void lcdMainOnBottom(){mainOnTop=false;}
inline void lcdSwap(){mainOnTop=!mainOnTop;}
inline void videoSetMode(int){}
inline void videoSetModeSub(int){}
inline void vramSetBankA(int){}
inline void vramSetBankC(int){}
inline int bgInit(int,int,int,int,int){shown[0]=true;return 0;}
inline int bgInitSub(int,int,int,int,int){shown[1]=true;return 1;}
inline void bgSetScale(int,int,int){}
inline void bgUpdate(){}
inline uint16_t* bgGetGfxPtr(int id){assert(id>=0&&id<2);return gfx[id];}
inline void bgHide(int id){assert(id>=0&&id<2);shown[id]=false;}
inline void bgShow(int id){assert(id>=0&&id<2);shown[id]=true;}
'''

HARNESS = r'''
#define B2SE_TEST_HOST
#include "diagnostics.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>
using namespace b2se;
#define CHECK(x) assert(x)
#include "fake_bus.h"
#include <nds.h>

static FakeBus bus;
#include "util.cpp"
#include "main.cpp"

using Cells=std::array<uint16_t,b2sui::Cols*b2sui::Rows>;
using Pixels=std::array<uint16_t,256*192>;
static unsigned groups=0;
static Cells cells(const b2sui::Screen& s){
    Cells result{};std::copy_n(s.map,result.size(),result.begin());return result;
}
static Pixels pixels(int id){
    Pixels result{};std::copy_n(gfx[id],result.size(),result.begin());return result;
}
static void routing(bool expectedSingle){
    assert(singleScreen()==expectedSingle);
    assert(mainOnTop && shown[1] && shown[0]!=expectedSingle);
    assert(top.pixels==gfx[0] && bottom.pixels==gfx[1]);
}
static bool lineStarts(unsigned y,const char* value){
    uint16_t expected[b2sui::Cols*b2sui::Rows]{};
    b2sui::Screen scratch{expected};
    b2sui::render(scratch,value);
    assert(scratch.y==0);
    return std::equal(expected,expected+scratch.x,bottom.map+y*b2sui::Cols);
}

struct Frame {unsigned down,repeat,held;};
static std::vector<Frame> frames;
static Frame current{};
static size_t cursor=0;
static void (*beforeKey)()=nullptr;
static Frame tap(unsigned key){return {key,key,key};}
void scanKeys(){
    assert(cursor<frames.size());
    if(beforeKey)beforeKey();
    current=frames[cursor++];
}
unsigned keysDown(){return current.down;}
unsigned keysDownRepeat(){return current.repeat;}
unsigned keysHeld(){return current.held;}
static void input(std::initializer_list<Frame> keys){
    frames.assign(keys);cursor=0;current={};
}
static void exhausted(){assert(cursor==frames.size());}
static void done(){++groups;}
static void noCartWrites(){assert(bus.romWrites==0 && bus.saveWrites==0);}

int main(int argc,char** argv){
    assert(argc==2||argc==3);
    initGraphics();routing(true);assert(screenSwitchCount()==0);done();
    if(argc==3){
        assert(std::strcmp(argv[2],"--cancel-priority")==0);
        input({tap(KEY_SELECT|KEY_B)});
        const auto key=getKey();exhausted();noCartWrites();
        // A confirmation loop cannot see the simultaneous cancellation when
        // SELECT replaces the original key mask. Keep this probe separate
        // until the owner approves the new priority contract.
        if(!(key&KEY_B)){
            std::fprintf(stderr,"RED SELECT+B: cancellation lost (key=%u)\n",key);
            return 1;
        }
        std::puts("PASS SELECT+B: cancellation delivered");
        return 0;
    }

    // Both maps and bitmap pixels remain intact; a hidden top receives updates.
    printTop("TOP");
    printBottom("BOTTOM");
    auto bottomCells=cells(bottom);auto bottomPixels=pixels(1);
    auto topCells=cells(top);auto topPixels=pixels(0);
    for(unsigned i=1;i<=32;++i){
        toggleScreens();routing(i%2==0);
        assert(screenSwitchCount()==i);
        assert(cells(bottom)==bottomCells&&pixels(1)==bottomPixels);
        assert(cells(top)==topCells&&pixels(0)==topPixels);
    }
    printTop(" NEW");assert(cells(top)!=topCells&&pixels(0)!=topPixels);
    topCells=cells(top);topPixels=pixels(0);
    toggleScreens();routing(false);
    assert(cells(top)==topCells&&pixels(0)==topPixels);
    assert(cells(bottom)==bottomCells&&pixels(1)==bottomPixels);
    auto count=screenSwitchCount();
    setSingleScreen(false);routing(false);
    setSingleScreen(true);routing(true);
    assert(screenSwitchCount()==count);done();

    for(bool ru:{true,false}){
        if(russianUi()!=ru)toggleLanguage();
        for(bool startSingle:{true,false}){
            setSingleScreen(startSingle);
            menu(false,3);
            bottomCells=cells(bottom);bottomPixels=pixels(1);
            count=screenSwitchCount();
            input({tap(KEY_SELECT),tap(KEY_SELECT),tap(KEY_DOWN),tap(KEY_SELECT|KEY_A),tap(KEY_B)});
            assert(getKey()==KEY_SELECT);routing(!startSingle);
            assert(cells(bottom)==bottomCells&&pixels(1)==bottomPixels);
            assert(getKey()==KEY_SELECT);routing(startSingle);
            assert(getKey()==KEY_DOWN);
            assert(getKey()==KEY_SELECT);routing(!startSingle);
            assert(getKey()==KEY_B);exhausted();
            assert(cells(bottom)==bottomCells&&pixels(1)==bottomPixels);
            assert(russianUi()==ru&&screenSwitchCount()==count+3);
            assert(lineStarts(15,ru?"A: выбрать":"A: select"));done();

            // Real confirmation: SELECT and SELECT+A cannot confirm.
            setSingleScreen(startSingle);count=screenSwitchCount();
            input({tap(KEY_SELECT),tap(KEY_SELECT|KEY_A),tap(KEY_B)});
            beforeKey=[](){
                assert(mainOnTop&&shown[1]);
                assert(lineStarts(2,russianUi()?"A: подтвердить":"A: confirm"));
            };
            assert(!confirm("SYNTHETIC"));beforeKey=nullptr;exhausted();
            assert(screenSwitchCount()==count+2);routing(startSingle);done();

            // Actual waiting loop accepts a fresh cancel after the toggle.
            input({tap(KEY_SELECT),tap(KEY_B)});
            waitKey();exhausted();routing(!startSingle);done();
        }
    }

    // Real menu loop, with no cart action: arrows, SELECT, language, exit.
    for(bool initial:{true,false}){
        setSingleScreen(initial);if(!russianUi())toggleLanguage();
        count=screenSwitchCount();
        input({tap(KEY_DOWN),tap(KEY_SELECT),tap(KEY_SELECT),tap(KEY_Y),tap(KEY_B)});
        beforeKey=[](){
            assert(mainOnTop&&shown[1]);
            assert(bottom.map[(cursor==0?3:4)*b2sui::Cols]=='>');
            assert(lineStarts(15,cursor<4?"A: выбрать":"A: select"));
        };
        runMenuAndClose("");beforeKey=nullptr;exhausted();
        routing(initial);assert(!russianUi()&&screenSwitchCount()==count+2);done();
    }

    // Test synthetic files only. '..' sorts first; two DOWN taps choose b.gba.
    auto folder=std::filesystem::path(argv[1]);
    std::filesystem::current_path(folder);
    std::ofstream("a.gba").put('a');std::ofstream("b.gba").put('b');
    for(bool ru:{true,false}){
        if(russianUi()!=ru)toggleLanguage();
        for(bool destructive:{false,true}){
            for(bool initial:{true,false}){
                setSingleScreen(initial);count=screenSwitchCount();
                input({tap(KEY_DOWN),tap(KEY_DOWN),tap(KEY_SELECT),
                       {0,KEY_SELECT,KEY_SELECT},tap(KEY_SELECT),
                       tap(KEY_SELECT|KEY_A|KEY_L),tap(KEY_A|KEY_L)});
                beforeKey=[](){
                    assert(mainOnTop&&shown[1]);
                    unsigned row=cursor==0?2:cursor==1?3:4;
                    assert(bottom.map[row*b2sui::Cols]=='*');
                    assert(lineStarts(1,"A:"));
                };
                auto path=browseForFile({".gba"},1024,false,destructive);
                beforeKey=nullptr;exhausted();
                assert(path==(folder/"b.gba").string());
                routing(!initial);assert(screenSwitchCount()==count+3);done();

                // START remains available after switching, no selection.
                input({tap(KEY_DOWN),tap(KEY_SELECT),tap(KEY_START)});
                assert(browseForFile({".gba"},1024,false,destructive).empty());
                exhausted();routing(initial);done();
            }
        }
    }
    // During a running operation B is independent of SELECT.
    setSingleScreen(true);count=screenSwitchCount();
    input({tap(KEY_SELECT|KEY_B)});
    writing=true;writeStop={};pollControls();writing=false;
    exhausted();assert(writeStop.requested);routing(false);
    assert(screenSwitchCount()==count+1);
    assert(lineStarts(15,russianUi()?"Остановка...":"Stopping..."));done();

    noCartWrites();
    std::printf("PASS screen contract: %u groups; zero fake cart writes\n",groups);
}
'''


def main():
    options = sys.argv[1:]
    if options not in ([], ["--cancel-priority"]):
        raise SystemExit("usage: test_screen_mode_contract.py [--cancel-priority]")
    with tempfile.TemporaryDirectory(prefix="b2s-screen-") as name:
        work = Path(name)
        (work / "nds.h").write_text(NDS, encoding="utf-8")
        (work / "screen.cpp").write_text(HARNESS, encoding="utf-8")
        games = work / "synthetic"
        games.mkdir()
        sources = ROOT / "arm9/source"
        command = [
            os.environ.get("CXX", "g++"), "-std=c++17", "-O2", "-Wall",
            "-Wextra", "-Werror", "-Wno-unused-function",
            "-I" + str(work), "-I" + str(ROOT / "tests/host_shim"),
            "-I" + str(ROOT / "tests"), "-I" + str(ROOT / "arm9/include"),
            "-I" + str(sources), str(work / "screen.cpp"),
        ]
        command.extend(str(sources / (name + ".cpp")) for name in (
            "diagnostics", "flasher", "save_test", "eeprom", "readback",
            "report", "file_browse",
        ))
        executable = work / "check"
        subprocess.run(command + ["-o", str(executable)], check=True, cwd=ROOT)
        return subprocess.run([str(executable), str(games)] + options,
                              cwd=work, timeout=30).returncode


if __name__ == "__main__":
    raise SystemExit(main())
