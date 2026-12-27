// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
static void cfiTable(uint8_t* q,uint32_t exp=23,uint16_t makerSet=2){
    memset(q,0,80);memcpy(q+0x10,"QRY",3);q[0x13]=makerSet&255;q[0x14]=makerSet>>8;
    q[0x27]=exp;q[0x2a]=5;q[0x2c]=1;uint32_t count=(1u<<exp)/(128*KiB)-1;
    q[0x2d]=count&255;q[0x2e]=count>>8;q[0x2f]=0;q[0x30]=2;
}
static void header(std::vector<uint8_t>& data){
    memcpy(data.data()+0xa0,"SYNTH TEST  ",12);data[0xb2]=0x96;uint8_t sum=0;
    for(unsigned i=0xa0;i<=0xbc;++i)sum-=data[i];
    data[0xbd]=sum-0x19;
}
static FILE* romFile(const std::vector<uint8_t>& data){FILE* f=tmpfile();CHECK(f);CHECK(fwrite(data.data(),1,data.size(),f)==data.size());rewind(f);return f;}
struct FakeBus:Bus{
    std::vector<uint16_t> rom;std::vector<uint8_t> save;
    uint8_t cfi[80];enum Mode{Read,Query,ID}mode=Read;
    bool acceptCfi=true,acceptID=true,saveWritable=true,flashSave=false,saveIdMode=false,failProgram=false,failReset=false;
    uint16_t maker=0xc2,device=0x22fc,ext1=0,ext2=0,saveID=0xc209;
    unsigned bufferLeft=0,bufferCount=0,bufferFaultAt=0,bufferWord=0;
    enum BufferFault { NoFault, IgnoreBuffer, PartialBuffer, WrongBuffer } bufferFault=NoFault;
    unsigned bankNo=0;bool aliasBanks=false;uint32_t badSaveAddr=0xffffffffu,transientSaveAddr=0xffffffffu;bool transientSave=true;
    uint32_t stuckWordBit=0,eraseStuckWord=0xffffffffu;
    uint32_t disturbOnWord=0xffffffffu,disturbWord=0xffffffffu;
    uint16_t disturbMask=0xffff;
    unsigned romWrites=0,saveWrites=0,erasures=0,programs=0,stage=0,saveStage=0;
    FakeBus(unsigned cap=8*MiB,unsigned sav=32*KiB):rom(cap/2),save(sav){
        cfiTable(cfi,23);
        // Nonuniform data to distinguish open bus, CFI and ID modes.
        for(unsigned i=0;i<rom.size();++i)rom[i]=uint16_t((i*17u)^(i>>16)^0x51a6);
        for(unsigned i=0;i<save.size();++i)save[i]=uint8_t(i*19u+(i>>8));
    }
    uint32_t clockMs() override {return erasures*20;}
    uint16_t readRom(uint32_t w) override {
        if(mode==Query)return w<80?cfi[w]:0;
        if(mode==ID)return w==0?maker:w==1?device:w==0xe?ext1:w==0xf?ext2:0;
        return rom[(w&~stuckWordBit)%rom.size()];
    }
    void writeRom(uint32_t w,uint16_t v) override{
        ++romWrites;
        if(stage==8){bufferLeft=v+1;bufferWord=0;stage=9;return;}
        if(stage==9){
            auto fault=bufferCount+1==bufferFaultAt?bufferFault:NoFault;
            bool store=fault==NoFault||(fault==PartialBuffer&&bufferWord==0)||(fault==WrongBuffer&&bufferWord!=0);
            if(store&&!failProgram)rom[(w&~stuckWordBit)%rom.size()]&=v;
            ++bufferWord;--bufferLeft;if(!bufferLeft)stage=10;return;
        }
        if(stage==10&&v==0x29){++bufferCount;stage=0;return;}
        if(stage==2&&v==0x25){stage=8;return;}
        if(stage==3){++programs;if(!failProgram){
            rom[(w&~stuckWordBit)%rom.size()]&=v;
            if(w==disturbOnWord&&disturbWord<rom.size())rom[disturbWord]&=disturbMask;
        }stage=0;return;}
        if(stage==5&&v==0x30){++erasures;uint32_t pos=w%(rom.size());std::fill(rom.begin()+pos,rom.begin()+pos+128*KiB/2,0xffff);if(eraseStuckWord>=pos&&eraseStuckWord<pos+128*KiB/2)rom[eraseStuckWord]=0xfffe;stage=0;return;}
        if(w==0&&(v==0xf0||v==0xff)){if(!failReset)mode=Read;stage=0;return;}
        if(w==0x55&&v==0x98&&acceptCfi){mode=Query;return;}
        if(w==0x555&&v==0xaa){stage=stage==4?6:1;return;}
        if(w==0x2aa&&v==0x55&&(stage==1||stage==6)){stage=stage==6?5:2;return;}
        if(w==0x555&&stage==2){
            if(v==0x90&&acceptID)mode=ID;
            else if(v==0x80){stage=4;return;}
            else if(v==0xa0){stage=3;return;}
        }
        stage=0;
    }
    uint8_t readSave(uint32_t a)override{
        if(flashSave&&saveIdMode&&a<2)return uint8_t(saveID>>(a?0:8));
        if(save.empty())return 0xff;
        uint32_t pos=(a+(flashSave&&!aliasBanks?bankNo*SaveWindow:0))%save.size();
        if(pos==transientSaveAddr&&transientSave){transientSave=false;return save[pos]^1;}
        return pos==badSaveAddr?save[pos]&0xfe:save[pos];
    }
    void writeSave(uint32_t a,uint8_t v)override{
        ++saveWrites;
        if(flashSave){
            if(saveStage==3){save[(a+(aliasBanks?0:bankNo*SaveWindow))%save.size()]&=v;saveStage=0;return;}
            if(saveStage==7){bankNo=v&1;saveStage=0;return;}
            if(a==0x5555&&v==0xaa){saveStage=saveStage==4?5:1;return;}
            if(a==0x2aaa&&v==0x55&&(saveStage==1||saveStage==5)){saveStage=saveStage==5?6:2;return;}
            if(a==0x5555&&saveStage==6&&v==0x10){std::fill(save.begin(),save.end(),0xff);saveStage=0;return;}
            if(a==0x5555&&saveStage==2){
                if(v==0x80){saveStage=4;return;}
                if(v==0xa0){saveStage=3;return;}
                if(v==0xb0){saveStage=7;return;}
                if(v==0x90){saveIdMode=true;}else if(v==0xf0)saveIdMode=false;
            }
            saveStage=0;
        }else if(saveWritable&&!save.empty())save[a%save.size()]=v;
    }

};
