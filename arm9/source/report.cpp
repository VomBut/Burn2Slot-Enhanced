// SPDX-License-Identifier: GPL-3.0-or-later
#include "report_io.h"
#include <cstring>
#include <algorithm>
#include <bitset>
#include <string_view>
#include <vector>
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
    // The initial stat is only a snapshot. Require actual EOF on the
    // opened descriptor so a valid report prefix cannot certify extra data.
    if(ok){
        ssize_t got;
        do{got=read(fd,buf,1);}while(got<0&&errno==EINTR);
        if(got!=0){saved=got<0?errno:EIO;ok=false;}
    }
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
static int fileIndex(const char* name,const char* prefix,bool temporary=false){
    if(strlen(name)!=12||strncasecmp(name,prefix,4)||strcasecmp(name+8,temporary?".TMP":".TXT"))return -1;
    int value=0;
    for(int k=4;k<8;++k){
        if(name[k]<'0'||name[k]>'9')return -1;
        value=value*10+name[k]-'0';
    }
    return value;
}
// A visible TMP reserves a number but is never a valid receipt. Include
// it when choosing the latest attempt or allocating the next number.
static bool newest(const std::string& dir,const char* prefix,int& last,int* latestTemp=nullptr,
                   const char* secondary=nullptr,std::bitset<10000>* testTemps=nullptr){
    int temp=-1;
    // Only suite review asks for T reservations from the same version.
    const char testPrefix[]={'T',prefix[1],prefix[2],prefix[3],0};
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
            if(latestTemp)*latestTemp=temp;
            return true;
        }
        if(testTemps){
            const int test=fileIndex(e->d_name,testPrefix,true);
            if(test>=0)(*testTemps)[unsigned(test)]=true;
        }
        auto idx=fileIndex(e->d_name,prefix);
        if(idx<0&&secondary)idx=fileIndex(e->d_name,secondary);
        if(idx<0){
            idx=fileIndex(e->d_name,prefix,true);
            if(idx<0&&secondary)idx=fileIndex(e->d_name,secondary,true);
            if(idx>temp)temp=idx;
        }
        if(idx>last)last=idx;
    }
}
// Collect compact reservations during the existing S scan (1250 data bytes).
// No extra directory iteration changes the report allocation fault boundary.
struct SuiteReservations {
    int latest=-1;
    std::bitset<10000> tests;
};
static bool newest(const std::string& dir,const char* prefix,int& last,SuiteReservations* reservations){
    return newest(dir,prefix,last,&reservations->latest,nullptr,&reservations->tests);
}
// A successful readback of B/R alone cannot detect an aliased S file.
static bool unchangedSuite(const std::string& dir,const SessionTrace* prior,Receipt& out,const char* where){
    if(!prior)return true;
    if(!prior->priorValid||prior->priorBody.empty()||fileIndex(prior->priorName.c_str(),"S606")<0){
        out.stage=where;out.error=EINVAL;return false;
    }
    if(verify((dir+prior->priorName).c_str(),prior->priorBody))return true;
    out.stage=where;out.error=errno?errno:EIO;return false;
}
// dir includes a trailing slash. Keep failed files for diagnosis.
static bool numbered(const std::string& dir,const std::string& body,Receipt& out,StoreFn store,const char* prefix,unsigned start,const SessionTrace* prior=nullptr){
    out={};describe(out,body);
    for(unsigned i=start;i<10000;++i){
        out.name=leaf(prefix,i);
        // Never pair a fresh B with a recovery file from another run.
        if(prefix[0]=='B'){
            auto recovery=dir+leaf("R606",i);
            // Check both reservations before opening B. Keep O_EXCL for late collisions.
            if(!absent(recovery.c_str())||
               !absent(recovery.replace(recovery.size()-3,3,"TMP").c_str())){
                if(errno==EEXIST)continue;
                out.stage="backup stat";out.error=errno?errno:EIO;return false;
            }
        }
        bool stored=store((dir+out.name).c_str(),body,&out.stage,&out.error);
        if((stored||out.error!=EEXIST)&&!unchangedSuite(dir,prior,out,"S after B")){
            ++out.attempts;return false; // no retry on suspected cross-file damage
        }
        if(stored){++out.attempts;return true;}
        if(out.error==EEXIST)continue;
        if(!out.attempts)out.firstError=out.error;
        if(++out.attempts>=2||out.error==EINVAL||out.error==ENOSPC||out.error==EROFS)return false;
    }
    out.stage="no free name";out.error=EEXIST;return false;
}
bool writeNumbered(const std::string& dir,const std::string& body,Receipt& out,StoreFn store,const SessionTrace* prior){
    out={};
    if(!unchangedSuite(dir,prior,out,"S before B"))return false;
    // A pair shares one namespace: the highest visible B or R, TXT or TMP,
    // reserves its number. Do not fill holes before older visible attempts.
    // A failed or incomplete directory scan is not permission to write.
    int last;
    if(!newest(dir,"B606",last,nullptr,"R606")){
        out.stage="report directory";out.error=errno?errno:EIO;return false;
    }
    if(!numbered(dir,body,out,store,"B606",unsigned(last+1),prior))return false;
    // Protect the last B report if the final directory entry is lost on power-off.
    // A separate exclusive write and readback is still not a persistence guarantee.
    std::string copy=out.name;copy[0]='R';
    const char* stage=nullptr;int error=0;
    bool copied=store((dir+copy).c_str(),body,&stage,&error);
    if(!unchangedSuite(dir,prior,out,"S after R"))return false;
    if(!copied){
        out.stage="backup R606";out.error=error?error:EIO;return false;
    }
    if(!verify((dir+out.name).c_str(),body)){
        out.stage="B recheck";out.error=errno?errno:EIO;return false;
    }
    return true;
}
bool writeSuiteReport(const std::string& dir,const std::string& body,Receipt& out){
    int last;
    if(!newest(dir,"S606",last)){out={};out.stage="suite directory";out.error=errno;return false;}
    return numbered(dir,body,out,storeTxt,"S606",unsigned(last+1));
}
static std::string sample(unsigned index){
    static const unsigned sizes[]={255,511,512,513,1023,1024,2048,2071,4096,8193};
    std::string body="B2S SD test "+leaf("T606",index)+"\n";
    while(body.size()<sizes[index%10]-11)body+=char('A'+(body.size()+index)%26);
    return body+"REPORT_END\n";
}
// Independent of cart and RAM state. Verify newest group including incomplete groups.
bool sdBatch(const std::string& dir,bool create,Receipt& out,unsigned& count,Progress cb){
    if(cb)cb(create?"SD CREATE":"SD VERIFY",0,10);
    count=0;out={};int last,temp;
    if(!newest(dir,"T606",last,&temp)){out.error=errno;out.stage="SD directory";return false;}
    last=last<0?-10:last/10*10;
    int start=create?last+10:last;
    if(start<0||start>=10000){out.error=create?ENOSPC:ENOENT;out.stage="batch";return false;}
    if(!create&&temp>=start){
        out.name=leaf("T606",temp);out.stage="SD temporary";out.error=EEXIST;return false;
    }
    for(int k=0;k<10;++k){
        unsigned idx=start+k;out.name=leaf("T606",idx);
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
// Match the host analyzer's key grammar. Keep non-field log lines and
// unknown unique keys, but never accept competing values or control bytes.
// Views reference the already bounded 32 KiB report; values are not copied.
static bool uniqueReportFields(const std::string& body){
    for(unsigned char ch:body)if((ch<0x20&&ch!='\n')||ch==0x7f)return false;
    std::vector<std::string_view> keys;keys.reserve(128);
    std::string_view whole(body);
    for(size_t start=0;start<body.size();){
        auto end=body.find('\n',start);
        if(end==std::string::npos)return false;
        auto line=whole.substr(start,end-start);auto eq=line.find('=');
        if(eq!=std::string_view::npos&&eq!=0){
            auto key=line.substr(0,eq);
            bool plain=true;
            for(char c:key)if(!((c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='_')){plain=false;break;}
            if(plain)keys.push_back(key);
        }
        start=end+1;
    }
    std::sort(keys.begin(),keys.end());
    return std::adjacent_find(keys.begin(),keys.end())==keys.end();
}
bool reviewSuite(const std::string& dir,SessionTrace& trace,Progress cb){
    trace.sdAttempted=true;trace.sdPassed=trace.priorValid=trace.priorMatched=false;
    trace.sdCreated=trace.sdVerified=0;trace.sdError=0;
    trace.priorBody.clear();trace.priorName.clear();trace.priorSummary.clear();trace.sdFile.clear();
    trace.priorBytes=trace.priorCrc=0;
    auto fail=[&](const char* stage,int e){trace.sdStage=stage;trace.sdError=e;return false;};
    int last;SuiteReservations temp;
    if(!newest(dir,"S606",last,&temp))return fail("suite directory",errno);
    if(last<0)return fail("no suite",ENOENT);
    trace.priorName=leaf("S606",last);
    if(temp.latest==last)return fail("previous temporary",EEXIST);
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
    if(body.find("Burn2Slot Enhanced v0.6.6 EXPERIMENTAL\n")!=0||
       pos==std::string::npos||pos+12+8+tail.size()!=body.size()||body.substr(pos+12+8)!=tail||
       body.find(tail)!=pos+12+8||
       !number(field(body,"BODY_CRC32"),16,crc)||
       crc!=(crc32Update(0xffffffffu,(const uint8_t*)body.data(),pos+1)^0xffffffffu))
        return fail("previous CRC/footer",EIO);
    if(!uniqueReportFields(body))return fail("previous fields",EINVAL);
    if(body.find("\nREPORT_export=")!=std::string::npos||body.find("\nREPORT_initial=")!=std::string::npos)
        return fail("unexpected report copy",EINVAL);
    // S is always captured before its own receipt exists, so only RUNNING
    // is legitimate. This does not claim the actual SD write succeeded.
    if(field(body,"SESSION_REPORT")!="RUNNING"||field(body,"CLOCK_ok")!="1"||field(body,"restored")!="1")
        return fail("previous state",EINVAL);
    uint32_t timing=0;
    if(!number(field(body,"SESSION_SD_ms"),10,timing))return fail("previous timing",EINVAL);
    uint32_t bytes=0,romCrc=0;
    auto mode=field(body,"SESSION_mode");
    const auto cache=field(body,"SD_cache_mode");
    if((cache!="default"&&cache!="bypass")||(cache=="bypass"&&mode=="suite_write"))
        return fail("previous cache mode",EINVAL);
    if((mode!="suite_read"&&mode!="suite_write")||field(body,"SESSION_checks")!="PASS"||
       field(body,"SESSION_SD_passed")!="1"||field(body,"READBACK_passed")!="1"||
       !number(field(body,"ROM_file_bytes"),10,bytes)||bytes<0xc0||bytes>MaxRom||
       !number(field(body,"ROM_crc"),16,romCrc))
        return fail("previous incomplete",EINVAL);
    if(field(body,"SESSION_SD_attempted")!="1"||field(body,"SESSION_SD_error")!="0"||
       field(body,"SESSION_SD_stage")!="verified"||field(body,"READBACK_attempted")!="1"||
       field(body,"READBACK_first_bad")!="FFFFFFFF"||
       field(body,"SESSION_SD_created")!="10"||field(body,"SESSION_SD_rechecked")!="10"||
       field(body,"SESSION_SOURCE_CLOSE")!="PASS"||field(body,"SESSION_SOURCE_CLOSE_errno")!="0"||
       field(body,"SESSION_FILE_READ")!="PASS"||field(body,"SESSION_READBACK")!="PASS"||
       field(body,"READBACK_complete")!="1"||field(body,"READBACK_bad_bytes")!="0")
        return fail("inconsistent stages",EINVAL);
    const bool write=mode=="suite_write",romOnly=write&&field(body,"ROM_save")=="None";
    // REL-04: a successful suite must agree with the raw test results.
    // Standalone manual EEPROM counters never belong in an A/X receipt.
    if(body.find("\nEEPROM_INIT_written_bytes=")!=std::string::npos||
       body.find("\nEEPROM_INIT_verified_bytes=")!=std::string::npos||
       body.find("\nMANUAL_ROM_result=")!=std::string::npos||
       body.find("\nMANUAL_result=")!=std::string::npos||
       body.find("\nMANUAL_stop=")!=std::string::npos)
        return fail("unexpected manual evidence",EINVAL);
    const char* active=write?"1":"0";
    const char* sram=write&&!romOnly?"1":"0";
    if(field(body,"ROM_program_verified")!=active||field(body,"ROM_test_attempted")!=active||
       field(body,"ROM_test_passed")!=active||field(body,"SAVE_test_attempted")!=sram||
       field(body,"SAVE_test_passed")!=sram||field(body,"SAVE_tested")!=sram)
        return fail("inconsistent test results",EINVAL);
    // QA-12: A is a fresh read-only snapshot. Historical active evidence
    // belongs to the live Cart or to a prior X, never to this A.
    if(!write){
        struct Required {const char* key;const char* value;};
        static constexpr Required fresh[]={
            {"command_probe","0"},
            {"ROM_program_verified","0"},
            {"ROM_full_test","0"},
            {"ROM_test_attempted","0"},
            {"ROM_test_passed","0"},
            {"ROM_test_bytes","0"},
            {"ROM_test_passes","0"},
            {"ROM_test_bad_bytes","0"},
            {"ROM_test_bad_bits","0"},
            {"ROM_test_first_bad","FFFFFFFF"},
            {"ROM_test_mirror","0"},
            {"ROM_test_reason","not tested"},
            {"ROM_elapsed_ms","0"},
            {"SAVE_type","Unknown"},
            {"SAVE_bytes","0"},
            {"SAVE_tested","0"},
            {"SAVE_test_attempted","0"},
            {"SAVE_test_passed","0"},
            {"SAVE_test_bytes","0"},
            {"SAVE_test_passes","0"},
            {"SAVE_test_bad_bytes","0"},
            {"SAVE_test_bad_bits","0"},
            {"SAVE_test_first_bad","FFFFFFFF"},
            {"SAVE_test_mirror","0"},
            {"SAVE_test_reason","not tested"},
            {"SAVE_elapsed_ms","0"},
            {"WRITE_probe","not attempted"},
            {"WRITE_mode","not started"},
            {"WRITE_fallback","none"},
            {"WRITE_fallback_sector","FFFFFFFF"},
            {"WRITE_elapsed_ms","0"},
            {"SAVE_mode","not attempted"},
            {"SAVE_quick_bad_bytes","0"},
            {"SAVE_quick_first_bad","FFFFFFFF"},
            {"SAVE_full_attempted","0"},
            {"SAVE_repeat_passed","0"},
            {"NOR_marker_base_word","0"},
            {"NOR_first_pass_skipped","0"},
            {"NOR_disjoint_markers","0"},
            {"NOR_second_pass_no_erase","0"},
            {"ERASE_verified_count","0"},
            {"ERASE_verified_ms","0"},
            {"ERASE_verified_KiBs","0"},
            {"WRITE_effective_KiBs","0"},
            {"AUTO_DETECT_ms","0"},
            {"AUTO_CHECK_ms","0"},
            {"AUTO_SAVE_ms","0"},
            {"AUTO_NOR_ms","0"},
            {"AUTO_WRITE_ms","0"},
            {"AUTO_VERIFY_ms","0"},
            {"AUTO_INIT_ms","0"},
        };
        for(const auto& item:fresh)
            if(field(body,item.key)!=item.value)return fail("stale read-only evidence",EINVAL);
        if(body.find("\nNOR_PREP_")!=std::string::npos||body.find("\nPREVIOUS_")!=std::string::npos)
            return fail("unexpected read-only trace",EINVAL);
    }
    if(write){
        uint32_t limit=0;
        if(field(body,"ROM_RTC_hint")!="0"||field(body,"capacity_uncertain")!="0"||
           !number(field(body,"ROM_limit"),10,limit)||limit<bytes||limit>MaxRom||
           field(body,"ROM_test_bytes")!=field(body,"ROM_limit")||
           field(body,"ROM_test_bad_bytes")!="0"||field(body,"ROM_test_bad_bits")!="0")
            return fail("inconsistent NOR evidence",EINVAL);
        if(romOnly){
            if(field(body,"ROM_save_bytes")!="0"||field(body,"ROM_save_source")!="CRC32+length database"||
               limit>=MaxRom)return fail("inconsistent no SAVE",EINVAL);
        }else{
            SaveInfo need,found;need.type=found.type=SaveType::Sram;
            if(field(body,"ROM_save")!="SRAM/FRAM"||field(body,"SAVE_type")!="SRAM/FRAM"||
               !number(field(body,"ROM_save_bytes"),10,need.bytes)||!knownSaveSize(need)||
               !number(field(body,"SAVE_bytes"),10,found.bytes)||!knownSaveSize(found)||
               found.bytes<need.bytes||field(body,"SAVE_test_bytes")!=field(body,"SAVE_bytes")||
               field(body,"SAVE_test_bad_bytes")!="0"||field(body,"SAVE_test_bad_bits")!="0")
                return fail("inconsistent SRAM evidence",EINVAL);
        }
    }
    if((!write||romOnly)&&(field(body,"SAVE_type")!="Unknown"||
       field(body,"SAVE_bytes")!="0"||field(body,"SAVE_test_bytes")!="0"))
        return fail("unexpected SAVE evidence",EINVAL);
    if(field(body,"SAVE_INIT_result")!=(write&&!romOnly?"PASS":"SKIP")||field(body,"SAVE_INIT_stop")!="0")
        return fail("inconsistent SAVE init",EINVAL);
    for(const char* key:{"SESSION_DETECT","SESSION_FILE_CHECK","SESSION_NOR","SESSION_WRITE","SESSION_VERIFY"})
        if(field(body,key)!=(write?"PASS":"SKIP"))return fail("inconsistent mode",EINVAL);
    for(const char* key:{"SESSION_SAVE","SESSION_INIT"})
        if(field(body,key)!=(write&&!romOnly?"PASS":"SKIP"))return fail("inconsistent SAVE mode",EINVAL);
    for(const char* key:{"READBACK_expected_bytes","READBACK_checked_bytes"})
        if(field(body,key)!=field(body,"ROM_file_bytes"))return fail("inconsistent length",EINVAL);
    for(const char* key:{"READBACK_expected_crc","READBACK_file_crc","READBACK_cart_crc"})
        if(field(body,key)!=field(body,"ROM_crc"))return fail("inconsistent CRC",EINVAL);
    auto lastName=field(body,"SESSION_SD_last");
    int index=fileIndex(lastName.c_str(),"T606");
    if(index<0||index%10!=9||leaf("T606",index)!=lastName)return fail("bad batch ID",EINVAL);
    std::string summary="PREVIOUS_mode="+mode+"\nPREVIOUS_checks=PASS\nPREVIOUS_SD_cache_mode="+cache+"\n";
    for(const char* key:{"AUTO_before_report_ms","AUTO_NOR_ms","AUTO_WRITE_ms","ERASE_verified_count","READBACK_checked_bytes","READBACK_bad_bytes","ROM_test_passes","SAVE_test_passes"}){
        auto v=field(body,key);uint32_t value;
        if(!number(v,10,value))return fail("previous metrics",EINVAL);
        summary+=std::string("PREVIOUS_")+key+"="+v+"\n";
    }
    // Commit metadata only after the whole report passes, before checking T files.
    trace.priorBytes=bytes;trace.priorCrc=romCrc;
    trace.priorBody.swap(body);trace.priorSummary=summary;trace.priorValid=true;
    // Check only the exact batch named by the validated suite. A newer
    // unrelated TMP cannot mask one inside these ten indices.
    const auto prefix=lastName.substr(0,4);
    for(int k=index;k>=index-9;--k)if(temp.tests[unsigned(k)]){
        trace.sdFile=leaf(prefix.c_str(),k);
        return fail("previous test temporary",EEXIST);
    }
    for(int k=index-9;k<=index;++k){
        trace.sdFile=leaf("T606",k);
        if(!verify((dir+trace.sdFile).c_str(),sample(k)))return fail("previous test file",errno);
        ++trace.sdVerified;
        if(cb)cb("SD VERIFY",trace.sdVerified,10);
    }
    trace.sdStage="previous batch verified";trace.sdPassed=true;return true;
}
}
