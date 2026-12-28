// SPDX-License-Identifier: GPL-3.0-or-later
#include "report_io.h"
#include <cstring>
#include <dirent.h>
#include <strings.h>
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
namespace b2se {
static bool absent(const char* p){struct stat st;if(stat(p,&st)==0){errno=EEXIST;return false;}return errno==ENOENT;}
static bool verify(const char* p,const std::string& expected){
    struct stat st;
    if(stat(p,&st)!=0)return false;
    if(size_t(st.st_size)!=expected.size()){errno=EIO;return false;}
    int fd=open(p,O_RDONLY);if(fd<0)return false;
    alignas(32) char buf[512];bool ok=true;size_t pos=0;uint32_t crc=0xffffffffu;
    while(pos<expected.size()){
        size_t n=expected.size()-pos;if(n>sizeof(buf))n=sizeof(buf);
        ssize_t got=read(fd,buf,n);
        if(got<0&&errno==EINTR)continue;
        if(got<=0||size_t(got)>n||memcmp(buf,expected.data()+pos,size_t(got))){ok=false;break;}
        crc=crc32Update(crc,(const uint8_t*)buf,size_t(got));
        pos+=size_t(got);
    }
    if(crc!=crc32Update(0xffffffffu,(const uint8_t*)expected.data(),expected.size()))ok=false;
    int saved=ok?0:EIO;
    if(close(fd)!=0){saved=errno;ok=false;}
    if(!ok)errno=saved;
    return ok;
}
bool saveReport(const char* path,const Cart& c,const RomInfo* r,const char** stage,int* error){
    return storeTxt(path,formatReport(c,r),stage,error);
}
bool storeTxt(const char* path,const std::string& expected,const char** stage,int* error){
    auto fail=[&](const char* why,int err){if(stage)*stage=why;if(error)*error=err;return false;};
    if(stage)*stage="start";
    if(error)*error=0;
    if(!path||!*path)return fail("path",EINVAL);
    if(!absent(path))return fail("target exists/stat",errno?errno:EEXIST);
    std::string tmp=path;
    // 8.3 scratch name for the DS FAT driver. Never overwrite a stale scratch file.
    auto dot=tmp.find_last_of('.'),slash=tmp.find_last_of('/');
    if(dot!=std::string::npos&&(slash==std::string::npos||dot>slash))tmp.resize(dot);
    tmp+=".TMP";
    if(tmp==path)return fail("temp path",EINVAL);
    if(!absent(tmp.c_str()))return fail("temp exists/stat",errno?errno:EEXIST);
    if(expected.size()<11||expected.compare(expected.size()-11,11,"REPORT_END\n"))return fail("incomplete",EINVAL);
    // Write the final 8.3 TXT directly: FAT rename can leave a complete TMP
    // on the card even after a same-session readback of the renamed file.
    // Exclusive creation protects earlier reports. Keep incomplete files for
    // diagnosis; never mark them verified, and the next report gets a new name.
    int fd=open(path,O_WRONLY|O_CREAT|O_EXCL,0666);if(fd<0)return fail("open TXT",errno);
    size_t pos=0;
    while(pos<expected.size()){
        ssize_t n=write(fd,expected.data()+pos,expected.size()-pos);
        if(n<0&&errno==EINTR)continue;
        if(n<=0||size_t(n)>expected.size()-pos){int e=n<0?errno:EIO;close(fd);return fail("write TXT",e);}
        pos+=size_t(n);
    }
    if(fsync(fd)!=0){int e=errno;close(fd);return fail("fsync TXT",e);}
    if(close(fd)!=0)return fail("close TXT",errno);
    if(!verify(path,expected))return fail("readback TXT",errno);
    if(stage)*stage="verified";
    return true;
}
static void describe(Receipt& out,const std::string& body){
    out.bytes=body.size();
    out.crc=crc32Update(0xffffffffu,(const uint8_t*)body.data(),body.size())^0xffffffffu;
}
static std::string leaf(const char* prefix,unsigned index){
    char name[24];snprintf(name,sizeof name,"%s%04u.TXT",prefix,index);return name;
}
// Only internally generated 8.3 filenames are opened. Never take a path from a report.
static int fileIndex(const char* name,const char* prefix){
    if(strlen(name)!=12||strncasecmp(name,prefix,4)||strcasecmp(name+8,".TXT"))return -1;
    int value=0;
    for(int k=4;k<8;++k){
        if(name[k]<'0'||name[k]>'9')return -1;
        value=value*10+name[k]-'0';
    }
    return value;
}
static bool newest(const std::string& dir,const char* prefix,int& last){
    last=-1;DIR* listing=opendir(dir.c_str());if(!listing)return false;
    for(;;){
        errno=0;auto e=readdir(listing);
        if(!e){
            int err=errno;
#ifdef ARM9
            if(err==ENOENT)err=0;
#endif
            if(closedir(listing)!=0&&!err)err=errno;
            if(err){errno=err;return false;}
            return true;
        }
        auto idx=fileIndex(e->d_name,prefix);if(idx>last)last=idx;
    }
}
// dir includes a trailing slash. Keep failed files for diagnosis.
static bool numbered(const std::string& dir,const std::string& body,Receipt& out,StoreFn store,const char* prefix,unsigned start){
    out={};describe(out,body);
    for(unsigned i=start;i<10000;++i){
        out.name=leaf(prefix,i);
        // Never pair a fresh B with a recovery file from another run.
        if(prefix[0]=='B'){
            auto recovery=dir+leaf("R324",i);
            // Check both reservations before opening B. Keep O_EXCL for late collisions.
            if(!absent(recovery.c_str())||
               !absent(recovery.replace(recovery.size()-3,3,"TMP").c_str())){
                if(errno==EEXIST)continue;
                out.stage="backup stat";out.error=errno?errno:EIO;return false;
            }
        }
        if(store((dir+out.name).c_str(),body,&out.stage,&out.error)){++out.attempts;return true;}
        if(out.error==EEXIST)continue;
        if(!out.attempts)out.firstError=out.error;
        if(++out.attempts>=2||out.error==EINVAL||out.error==ENOSPC||out.error==EROFS)return false;
    }
    out.stage="no free name";out.error=EEXIST;return false;
}
bool writeNumbered(const std::string& dir,const std::string& body,Receipt& out,StoreFn store){
    if(!numbered(dir,body,out,store,"B324",0))return false;
    // Protect the last B report if the final directory entry is lost on power-off.
    // A separate exclusive write and readback is still not a persistence guarantee.
    std::string copy=out.name;copy[0]='R';
    const char* stage=nullptr;int error=0;
    if(!storeTxt((dir+copy).c_str(),body,&stage,&error)){
        out.stage="backup R324";out.error=error?error:EIO;return false;
    }
    if(!verify((dir+out.name).c_str(),body)){
        out.stage="B recheck";out.error=errno?errno:EIO;return false;
    }
    return true;
}
bool writeSuiteReport(const std::string& dir,const std::string& body,Receipt& out){
    int last;
    if(!newest(dir,"S324",last)){out={};out.stage="suite directory";out.error=errno;return false;}
    return numbered(dir,body,out,storeTxt,"S324",unsigned(last+1));
}
static std::string sample(unsigned index){
    static const unsigned sizes[]={255,511,512,513,1023,1024,2048,2071,4096,8193};
    std::string body="B2S SD test "+leaf("T324",index)+"\n";
    while(body.size()<sizes[index%10]-11)body+=char('A'+(body.size()+index)%26);
    return body+"REPORT_END\n";
}
// Independent of cart and RAM state. Verify newest group including incomplete groups.
bool sdBatch(const std::string& dir,bool create,Receipt& out,unsigned& count,Progress cb){
    if(cb)cb(create?"SD CREATE":"SD VERIFY",0,10);
    count=0;out={};int last;
    if(!newest(dir,"T324",last)){out.error=errno;out.stage="SD directory";return false;}
    last=last<0?-10:last/10*10;
    int start=create?last+10:last;
    if(start<0||start>=10000){out.error=create?ENOSPC:ENOENT;out.stage="batch";return false;}
    for(int k=0;k<10;++k){
        unsigned idx=start+k;out.name=leaf("T324",idx);
        auto path=dir+out.name,body=sample(idx);describe(out,body);
        if(create){
            if(!storeTxt(path.c_str(),body,&out.stage,&out.error))return false;
        }else if(!verify(path.c_str(),body)){out.stage="SD compare";out.error=errno;return false;}
        ++count;
        if(cb)cb(create?"SD CREATE":"SD VERIFY",count,10);
    }
    out.stage="verified";return true;
}
bool sdSessionCheck(const std::string& dir,SessionTrace& trace,Progress cb){
    trace.sdAttempted=true;trace.sdPassed=false;trace.sdCreated=trace.sdVerified=0;
    trace.sdError=0;trace.sdFile.clear();trace.sdStage="create";
    Receipt a,b;
    if(!sdBatch(dir,true,a,trace.sdCreated,cb)){
        trace.sdStage=a.stage;trace.sdError=a.error;trace.sdFile=a.name;return false;
    }
    trace.sdFile=a.name;trace.sdStage="recheck";
    if(!sdBatch(dir,false,b,trace.sdVerified,cb)){
        trace.sdStage=b.stage;trace.sdError=b.error;trace.sdFile=b.name;return false;
    }
    if(trace.sdCreated!=10||trace.sdVerified!=10||b.name!=a.name){
        trace.sdStage="batch mismatch";trace.sdError=EIO;return false;
    }
    trace.sdStage="verified";trace.sdPassed=true;return true;
}
// Only a bounded, complete, CRC-checked suite can supply comparison data.
// CRC is for accidental corruption. No file content can authorize a write.
static bool number(const std::string& s,unsigned radix,uint32_t& out){
    if(s.empty()||s.size()>10||(radix==16&&s.size()!=8))return false;
    uint64_t n=0;
    for(char c:s){
        unsigned digit=c>='0'&&c<='9'?unsigned(c-'0'):c>='A'&&c<='F'?unsigned(c-'A'+10):16;
        if(digit>=radix)return false;
        n=n*radix+digit;if(n>0xffffffffu)return false;
    }
    out=uint32_t(n);return true;
}
static std::string field(const std::string& s,const char* key){
    std::string token=std::string("\n")+key+"=";
    auto pos=s.find(token);
    if(pos==std::string::npos||s.find(token,pos+1)!=std::string::npos)return {};
    pos+=token.size();auto end=s.find('\n',pos);
    if(end==std::string::npos||end-pos>64)return {};
    return s.substr(pos,end-pos);
}
bool reviewSuite(const std::string& dir,SessionTrace& trace,Progress cb){
    trace.sdAttempted=true;trace.sdPassed=trace.priorValid=trace.priorMatched=false;
    trace.sdCreated=trace.sdVerified=0;trace.sdError=0;
    trace.priorName.clear();trace.priorSummary.clear();trace.sdFile.clear();
    trace.priorBytes=trace.priorCrc=0;
    auto fail=[&](const char* stage,int e){trace.sdStage=stage;trace.sdError=e;return false;};
    int last;
    if(!newest(dir,"S324",last))return fail("suite directory",errno);
    if(last<0)return fail("no suite",ENOENT);
    trace.priorName=leaf("S324",last);
    auto path=dir+trace.priorName;
    struct stat st;
    if(stat(path.c_str(),&st))return fail("previous stat",errno);
    if(st.st_size<64||st.st_size>32768)return fail("previous size",EIO);
    std::string body(size_t(st.st_size),'\0');
    FILE* f=fopen(path.c_str(),"rb");if(!f)return fail("previous open",errno);
    bool ok=fread(&body[0],1,body.size(),f)==body.size()&&fgetc(f)==EOF&&!ferror(f);
    if(fclose(f)!=0||!ok)return fail("previous read",EIO);
    const std::string tail="\nREPORT_END\n";
    auto pos=body.rfind("\nBODY_CRC32=");
    uint32_t crc=0;
    if(body.find("Burn2Slot Enhanced v0.3.24 EXPERIMENTAL\n")!=0||
       pos==std::string::npos||pos+12+8+tail.size()!=body.size()||body.substr(pos+12+8)!=tail||
       !number(field(body,"BODY_CRC32"),16,crc)||
       crc!=(crc32Update(0xffffffffu,(const uint8_t*)body.data(),pos+1)^0xffffffffu))
        return fail("previous CRC/footer",EIO);
    uint32_t bytes=0,romCrc=0;
    auto mode=field(body,"SESSION_mode");
    if((mode!="suite_read"&&mode!="suite_write")||field(body,"SESSION_checks")!="PASS"||
       field(body,"SESSION_SD_passed")!="1"||field(body,"READBACK_passed")!="1"||
       !number(field(body,"ROM_file_bytes"),10,bytes)||bytes<0xc0||bytes>MaxRom||
       !number(field(body,"ROM_crc"),16,romCrc))
        return fail("previous incomplete",EINVAL);
    if(field(body,"SESSION_SD_attempted")!="1"||field(body,"SESSION_SD_error")!="0"||
       field(body,"SESSION_SD_stage")!="verified"||field(body,"READBACK_attempted")!="1"||
       field(body,"READBACK_first_bad")!="FFFFFFFF"||
       field(body,"SESSION_SD_created")!="10"||field(body,"SESSION_SD_rechecked")!="10"||
       field(body,"SESSION_FILE_READ")!="PASS"||field(body,"SESSION_READBACK")!="PASS"||
       field(body,"READBACK_complete")!="1"||field(body,"READBACK_bad_bytes")!="0")
        return fail("inconsistent stages",EINVAL);
    for(const char* key:{"SESSION_DETECT","SESSION_FILE_CHECK","SESSION_SAVE","SESSION_NOR","SESSION_WRITE","SESSION_VERIFY","SESSION_INIT"})
        if(field(body,key)!=(mode=="suite_write"?"PASS":"SKIP"))return fail("inconsistent mode",EINVAL);
    for(const char* key:{"READBACK_expected_bytes","READBACK_checked_bytes"})
        if(field(body,key)!=field(body,"ROM_file_bytes"))return fail("inconsistent length",EINVAL);
    for(const char* key:{"READBACK_expected_crc","READBACK_file_crc","READBACK_cart_crc"})
        if(field(body,key)!=field(body,"ROM_crc"))return fail("inconsistent CRC",EINVAL);
    auto lastName=field(body,"SESSION_SD_last");
    int index=fileIndex(lastName.c_str(),"T324");
    if(index<0||index%10!=9||leaf("T324",index)!=lastName)return fail("bad batch ID",EINVAL);
    std::string summary="PREVIOUS_mode="+mode+"\nPREVIOUS_checks=PASS\n";
    for(const char* key:{"AUTO_before_report_ms","AUTO_NOR_ms","AUTO_WRITE_ms","ERASE_verified_count","READBACK_checked_bytes","READBACK_bad_bytes","ROM_test_passes","SAVE_test_passes"}){
        auto v=field(body,key);uint32_t value;
        if(!number(v,10,value))return fail("previous metrics",EINVAL);
        summary+=std::string("PREVIOUS_")+key+"="+v+"\n";
    }
    // Commit metadata only after the whole report passes, before checking T files.
    trace.priorBytes=bytes;trace.priorCrc=romCrc;
    trace.priorSummary=summary;trace.priorValid=true;
    for(int k=index-9;k<=index;++k){
        trace.sdFile=leaf("T324",k);
        if(!verify((dir+trace.sdFile).c_str(),sample(k)))return fail("previous test file",errno);
        ++trace.sdVerified;
        if(cb)cb("SD VERIFY",trace.sdVerified,10);
    }
    trace.sdStage="previous batch verified";trace.sdPassed=true;return true;
}
}
