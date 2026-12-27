#include "text_screen.h"
#include "font.inc"
#include <cassert>
#include <iostream>
#include <string>
int main(){
    uint16_t map[1024]={};
    b2sui::Screen s{map,0,0};b2sui::clear(s);
    b2sui::render(s,"Русский Ёё");
    assert(map[0]==144&&map[1]==179&&map[2]==177&&map[8]==192&&map[9]==193);
    b2sui::render(s,"\x1b[2J");
    assert(s.x==0&&s.y==0&&map[0]==32&&map[9]==32);
    b2sui::render(s,"\x1b[5;2HOK");
    assert(map[5*32+2]=='O'&&map[5*32+3]=='K');
    b2sui::render(s,"\x1b[2J12345678901234567890123456789012\nNEXT");
    assert(map[32]=='N'&&map[64]==32);
    for(int i=0;i<40;++i)b2sui::render(s,"\nТест");
    assert(s.y==b2sui::Rows-1&&s.x==4);
    uint16_t pix[256*192+2]={};pix[256*192]=0x1234;pix[256*192+1]=0x5678;
    uint16_t font[194*16]={};font['A'*16]=1;
    b2sui::Screen bitmap{map,0,0,pix,font};
    b2sui::clear(bitmap);
    b2sui::render(bitmap,"A");
    assert(pix[2*256]==b2sui::Fg&&pix[2*256+1]==b2sui::Bg);
    b2sui::render(bitmap,"\x1b[18;31HA");
    assert(pix[(18*10+2)*256+31*8]==b2sui::Fg);
    assert(pix[256*192]==0x1234&&pix[256*192+1]==0x5678);
    // The imported GBA A has two-pixel strokes and a six-pixel crossbar.
    assert(b2sui::fontPixel(fontTiles,'A',2,1)&&b2sui::fontPixel(fontTiles,'A',3,1));
    assert(!b2sui::fontPixel(fontTiles,'A',4,1)&&b2sui::fontPixel(fontTiles,'A',7,3));
    std::cout<<"PASS: UTF-8 Cyrillic, clear, cursor, wrap, scrolling\n";
}
