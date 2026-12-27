#pragma once
#include <stdint.h>
namespace b2sui {
constexpr unsigned Cols=32, Rows=19, CellW=8, CellH=10;
struct Screen {
    volatile uint16_t* map=nullptr;unsigned x=0,y=0;
    volatile uint16_t* pixels=nullptr;const uint16_t* font=nullptr;
};
constexpr uint16_t Bg=0x8000|0x51a7, Fg=0xffff;
inline bool fontPixel(const uint16_t* font,unsigned ch,unsigned x,unsigned y){
    return ((font[ch*16+y*2+x/4]>>(4*(x%4)))&15)!=0;
}
inline void paint(Screen& s,unsigned x,unsigned y,unsigned ch){
    if(!s.pixels||!s.font)return;
    for(unsigned dy=0;dy<CellH;++dy)for(unsigned dx=0;dx<CellW;++dx){
        bool on=dy>=1&&dy<=8&&fontPixel(s.font,ch,dx,dy-1);
        s.pixels[(y*CellH+dy+1)*256+x*CellW+dx]=on?Fg:Bg;
    }
}
inline void cell(Screen& s,unsigned x,unsigned y,unsigned ch){
    if(s.map[y*Cols+x]==ch)return;
    s.map[y*Cols+x]=ch;paint(s,x,y,ch);
}
inline void clear(Screen& s){
    for(unsigned i=0;i<Cols*Rows;++i)s.map[i]=32;
    if(s.pixels)for(unsigned i=0;i<256*192;++i)s.pixels[i]=Bg;
    s.x=s.y=0;
}
inline void advance(Screen& s){
    s.x=0;if(++s.y<Rows)return;
    for(unsigned y=0;y<Rows-1;++y)for(unsigned x=0;x<Cols;++x)cell(s,x,y,s.map[(y+1)*Cols+x]);
    for(unsigned x=0;x<Cols;++x)cell(s,x,Rows-1,32);
    s.y=Rows-1;
}
inline unsigned glyph(unsigned cp){
    if(cp<128)return cp;
    if(cp>=0x410&&cp<=0x44f)return cp-0x410+128;
    if(cp==0x401)return 192;
    if(cp==0x451)return 193;
    return '?';
}
inline void render(Screen& s,const char* str){
    const unsigned char* p=(const unsigned char*)str;
    while(*p){
        unsigned ch=*p++;
        if(ch==27&&*p=='['){ // only supported clear and cursor-position sequences
            ++p;unsigned a=0,b=0;while(*p>='0'&&*p<='9')a=a*10+*p++-'0';
            if(*p==';'){++p;while(*p>='0'&&*p<='9')b=b*10+*p++-'0';}
            if(*p=='J'&&a==2)clear(s);
            if(*p=='H'){s.y=a<Rows?a:Rows-1;s.x=b<Cols?b:Cols-1;}
            if(*p)++p;
            continue;
        }
        if(ch=='\n'){advance(s);continue;}if(ch=='\r'){s.x=0;continue;}
        if(ch>=0xc2&&ch<=0xdf&&(*p&0xc0)==0x80){ch=((ch&31)<<6)|(*p++&63);}
        else if(ch>=128){while((*p&0xc0)==0x80)++p;ch='?';}
        if(ch<32)continue;
        // Delayed wrap avoids a blank line for exactly 32 characters plus newline.
        if(s.x==Cols)advance(s);
        cell(s,s.x++,s.y,glyph(ch));
    }
}
}
