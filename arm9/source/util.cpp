#include "util.h"
#include <cstring>
#include "font.inc"
#include "text_screen.h"
namespace {
using namespace b2sui;
Screen top,bottom;
uint16_t topMap[Cols*Rows],bottomMap[Cols*Rows];
bool single=true, russian=true;
int topBg=-1,bottomBg=-1;
unsigned switches=0;
int out(Screen& s,const char* fmt,va_list args){
    char buffer[2048];int n=vsnprintf(buffer,sizeof(buffer),fmt,args);if(n>=0)render(s,buffer);return n;
}
}
void initGraphics(){
    lcdMainOnTop();
    videoSetMode(MODE_5_2D);videoSetModeSub(MODE_5_2D);
    vramSetBankA(VRAM_A_MAIN_BG);vramSetBankC(VRAM_C_SUB_BG);
    int a=topBg=bgInit(3,BgType_Bmp16,BgSize_B16_256x256,0,0);
    int b=bottomBg=bgInitSub(3,BgType_Bmp16,BgSize_B16_256x256,0,0);
    bgSetScale(a,1<<8,1<<8);bgSetScale(b,1<<8,1<<8);bgUpdate();
    BG_PALETTE[0]=BG_PALETTE_SUB[0]=0;
    top={topMap,0,0,bgGetGfxPtr(a),fontTiles};bottom={bottomMap,0,0,bgGetGfxPtr(b),fontTiles};
    clear(top);clear(bottom);setSingleScreen(true);
}
void setSingleScreen(bool v){
    single=v;
    // libnds 2.0.2 powerOn/Off ignores ARM7 backlight bits on ARM9.
    // Leave physical power alone; explicitly hide/show the top video layer.
    lcdMainOnTop();
    bgShow(bottomBg);
    BG_PALETTE[0]=0;
    if(single)bgHide(topBg);else bgShow(topBg);
}
bool singleScreen(){return single;}
void toggleScreens(){++switches;setSingleScreen(!single);}
unsigned screenSwitchCount(){return switches;}
bool russianUi(){return russian;}
void toggleLanguage(){russian=!russian;}
const char* tr(const char* ru,const char* en){return russian?ru:en;}
int printBottom(const char* fmt,...){va_list a;va_start(a,fmt);int n=out(bottom,fmt,a);va_end(a);return n;}
void printTop(const char* fmt,...){va_list a;va_start(a,fmt);out(top,fmt,a);va_end(a);}
