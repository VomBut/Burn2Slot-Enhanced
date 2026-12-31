// SPDX-License-Identifier: GPL-3.0-or-later
#include "save_backup.h"
#include "diagnostics.h" // existing CRC32 implementation
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

namespace b2se::save_backup {
namespace {
constexpr size_t HeaderSize = 188, TagSize = 64, Chunk = 1024;
using Header = std::array<uint8_t, HeaderSize>;
constexpr uint32_t SizeLimit = 128u * 1024u;
bool validTag(const std::string& s) {
    return !s.empty() && s.size() <= TagSize && s.find('\0') == std::string::npos &&
           s.find_first_not_of(" \t\r\n") != std::string::npos;
}
bool validSize(Payload p, uint32_t n) {
    switch (p) {
    case Payload::Sram: return n >= 256 && n <= 65536 && !(n & (n-1));
    case Payload::Flash: return n == 65536 || n == 131072;
    case Payload::Eeprom: return n == 512 || n == 8192;
    default: return false;
    }
}
Status checkAttempt(ReadOnlySource& src, const Attempt& a) {
    const Identity& i = a.old;
    if (!a.session || !a.generation || !a.operation || !i.romBytes ||
        i.romBytes > b2se::MaxRom || !validTag(i.profile) || !validTag(i.layout))
        return Status::InvalidIdentity;
    if (!src.current(a)) return Status::Stale;
    if (i.medium == Medium::None)
        return i.payload == Payload::None && i.bytes == 0 && a.oldNoSaveProven
               ? Status::NoOldSave : Status::InvalidIdentity;
    if (i.medium != Medium::Separate && i.medium != Medium::BatterylessNor)
        return Status::InvalidIdentity;
    if (a.oldNoSaveProven || !i.bytes || i.bytes > SizeLimit ||
        !validSize(i.payload, i.bytes) ||
        (i.medium == Medium::BatterylessNor && i.payload != Payload::Sram))
        return Status::InvalidIdentity;
    return a.safeRead ? Status::Verified : Status::UntrustedRead;
}
bool sameAttempt(const Attempt& a, const Attempt& b) {
    const auto& x=a.old; const auto& y=b.old;
    return a.session==b.session && a.generation==b.generation && a.operation==b.operation &&
        a.safeRead==b.safeRead && a.oldNoSaveProven==b.oldNoSaveProven &&
        x.romCrc==y.romCrc && x.romBytes==y.romBytes && x.medium==y.medium &&
        x.payload==y.payload && x.bytes==y.bytes && x.profile==y.profile && x.layout==y.layout;
}
bool validPath(const std::string& p) {
    return !p.empty() && p.size()<=255 && p.find('\0')==std::string::npos;
}
void le32(uint8_t* p, uint32_t v) {
    for (unsigned k=0;k<4;++k) p[k]=uint8_t(v>>(8*k));
}
void le64(uint8_t* p, uint64_t v) {
    for (unsigned k=0;k<8;++k) p[k]=uint8_t(v>>(8*k));
}
Header header(const Attempt& a) {
    Header h{};
    std::memcpy(h.data(),"B2SV",4);
    le32(h.data()+4,1);
    le32(h.data()+8,uint32_t(a.old.medium)); le32(h.data()+12,uint32_t(a.old.payload));
    le32(h.data()+16,a.old.romCrc); le32(h.data()+20,a.old.romBytes);
    le32(h.data()+24,a.old.bytes);
    le64(h.data()+28,a.session); le64(h.data()+36,a.generation); le64(h.data()+44,a.operation);
    le32(h.data()+52,uint32_t(a.old.profile.size())); le32(h.data()+56,uint32_t(a.old.layout.size()));
    std::memcpy(h.data()+60,a.old.profile.data(),a.old.profile.size());
    std::memcpy(h.data()+124,a.old.layout.data(),a.old.layout.size());
    return h;
}
bool writeExact(FileOps& file, int fd, const uint8_t* buf, size_t n) {
    while (n) {
        auto k=file.write(fd,buf,n);
        if (k<=0 || size_t(k)>n) return false;
        buf+=k; n-=size_t(k);
    }
    return true;
}
Status readExact(FileOps& file, int fd, uint8_t* buf, size_t n) {
    while (n) {
        auto k=file.read(fd,buf,n);
        if (k<0 || size_t(k)>n) return Status::FileRead;
        if (!k) return Status::FileLength;
        buf+=k; n-=size_t(k);
    }
    return Status::Verified;
}
Status sourceExact(ReadOnlySource& src, const Attempt& a, uint32_t off, uint8_t* buf, size_t n) {
    if (!src.current(a)) return Status::Stale;
    auto got=src.readAt(off,buf,n);
    if (!src.current(a)) return Status::Stale;
    if (got<0) return Status::SourceReadFailed;
    return size_t(got)==n ? Status::Verified : Status::SourceLength;
}
Status sourceEof(ReadOnlySource& src, const Attempt& a) {
    uint8_t v=0;
    if (!src.current(a)) return Status::Stale;
    auto got=src.readAt(a.old.bytes,&v,1); // logical EOF; no physical access
    if (!src.current(a)) return Status::Stale;
    if (got<0) return Status::SourceReadFailed;
    return got==0 ? Status::Verified : Status::SourceLength;
}
Status closeChecked(FileOps& f, int fd, Status status) {
    const bool ok=f.close(fd);
    return status==Status::Verified && !ok ? Status::FileClose : status;
}
Status writePayload(FileOps& f, int fd, ReadOnlySource& src, const Attempt& a, uint32_t& crc) {
    const auto h=header(a);
    if (!src.current(a)) return Status::Stale;
    if (!writeExact(f,fd,h.data(),h.size())) return Status::FileWrite;
    std::array<uint8_t,Chunk> buf{};
    crc=0xffffffffu;
    for (uint32_t off=0;off<a.old.bytes;) {
        const size_t n=std::min<size_t>(buf.size(),a.old.bytes-off);
        auto s=sourceExact(src,a,off,buf.data(),n);
        if (s!=Status::Verified) return s;
        crc=crc32Update(crc,buf.data(),n);
        if (!writeExact(f,fd,buf.data(),n)) return Status::FileWrite;
        if (!src.current(a)) return Status::Stale;
        off+=uint32_t(n);
    }
    auto s=sourceEof(src,a);
    if (s!=Status::Verified) return s;
    crc^=0xffffffffu;
    uint8_t tail[4]; le32(tail,crc);
    if (!writeExact(f,fd,tail,sizeof(tail))) return Status::FileWrite;
    if (!src.current(a)) return Status::Stale;
    if (!f.sync(fd)) return Status::FileSync;
    return src.current(a) ? Status::Verified : Status::Stale;
}
Status comparePayload(FileOps& f, int fd, ReadOnlySource* src, const Attempt& a, uint32_t expected) {
    const auto want=header(a);
    Header got{};
    auto s=readExact(f,fd,got.data(),got.size());
    if (s!=Status::Verified) return s;
    if (got!=want) return Status::MetadataMismatch;
    std::array<uint8_t,Chunk> fileBytes{}, sourceBytes{};
    uint32_t crc=0xffffffffu;
    for (uint32_t off=0;off<a.old.bytes;) {
        const size_t n=std::min<size_t>(Chunk,a.old.bytes-off);
        if (src && !src->current(a)) return Status::Stale;
        s=readExact(f,fd,fileBytes.data(),n);
        if (s!=Status::Verified) return s;
        if (src) {
            s=sourceExact(*src,a,off,sourceBytes.data(),n);
            if (s!=Status::Verified) return s;
            if (std::memcmp(fileBytes.data(),sourceBytes.data(),n)!=0) return Status::ContentMismatch;
        }
        crc=crc32Update(crc,fileBytes.data(),n);
        off+=uint32_t(n);
    }
    if (src) {
        s=sourceEof(*src,a);
        if (s!=Status::Verified) return s;
    }
    uint8_t tail[4], wantTail[4];le32(wantTail,expected);
    s=readExact(f,fd,tail,sizeof(tail));
    if (s!=Status::Verified) return s;
    if ((crc^0xffffffffu)!=expected || std::memcmp(tail,wantTail,sizeof(tail))!=0)
        return Status::ContentMismatch;
    uint8_t extra=0;const auto n=f.read(fd,&extra,1);
    if (n<0) return Status::FileRead;
    if (n!=0) return Status::FileLength;
    return (!src || src->current(a)) ? Status::Verified : Status::Stale;
}
Status reopenVerify(FileOps& f, ReadOnlySource& src, const Attempt& a, const std::string& path, uint32_t crc) {
    if (!src.current(a)) return Status::Stale;
    int fd=f.openRead(path.c_str());
    if (fd<0) return Status::FileOpen;
    auto s=closeChecked(f,fd,comparePayload(f,fd,&src,a,crc));
    if (s!=Status::Verified) return s;
    return src.current(a) ? Status::Verified : Status::Stale;
}
} // namespace
int PosixFiles::createExclusive(const char* p) {
    int fd;do{fd=::open(p,O_WRONLY|O_CREAT|O_EXCL,0666);}while(fd<0&&errno==EINTR);
    return fd;
}
int PosixFiles::openRead(const char* p) {
    int fd;do{fd=::open(p,O_RDONLY);}while(fd<0&&errno==EINTR);
    return fd;
}
std::ptrdiff_t PosixFiles::write(int fd,const uint8_t* p,size_t n) {
    ssize_t r;do{r=::write(fd,p,n);}while(r<0&&errno==EINTR);return r;
}
std::ptrdiff_t PosixFiles::read(int fd,uint8_t* p,size_t n) {
    ssize_t r;do{r=::read(fd,p,n);}while(r<0&&errno==EINTR);return r;
}
bool PosixFiles::sync(int fd) {
    int r;do{r=::fsync(fd);}while(r<0&&errno==EINTR);return r==0;
}
bool PosixFiles::close(int fd) { return ::close(fd)==0; } // never retry a potentially closed fd
CaptureResult capture(FileOps& f, ReadOnlySource& src, const Attempt& a, const std::string& path) {
    auto s=checkAttempt(src,a);
    if (s!=Status::Verified) return {s,{}};
    if (!validPath(path)) return {Status::InvalidPath,{}};
    int fd=f.createExclusive(path.c_str());if (fd<0) return {Status::CreateFailed,{}};
    uint32_t crc=0;
    s=closeChecked(f,fd,writePayload(f,fd,src,a,crc));
    if (s!=Status::Verified) return {s,{}};
    s=reopenVerify(f,src,a,path,crc);
    if (s!=Status::Verified) return {s,{}};
    Receipt receipt;receipt.valid_=true;receipt.attempt_=a;receipt.path_=path;receipt.crc_=crc;
    return {Status::Verified,receipt};
}
bool Receipt::storedIntact(FileOps& f) const {
    if (!valid_ || !validPath(path_)) return false;
    const int fd=f.openRead(path_.c_str());
    if (fd<0) return false;
    return closeChecked(f,fd,comparePayload(f,fd,nullptr,attempt_,crc_))==Status::Verified;
}
Status verifyPrerequisite(FileOps& f, ReadOnlySource& src, const Attempt& a, const Receipt* receipt) {
    const auto s=checkAttempt(src,a);
    if (s==Status::NoOldSave) return receipt ? Status::ReceiptMismatch : s;
    if (s!=Status::Verified) return s;
    if (!receipt || !receipt->valid_ || !sameAttempt(a,receipt->attempt_) || !validPath(receipt->path_))
        return Status::ReceiptMismatch;
    return reopenVerify(f,src,a,receipt->path_,receipt->crc_);
}
const char* statusText(Status s) {
    switch(s) {
    case Status::Verified:return "old SAVE backup verified";
    case Status::NoOldSave:return "old game confirmed no SAVE";
    case Status::InvalidIdentity:return "old SAVE identity or layout unknown";
    case Status::Stale:return "old SAVE evidence stale or cancelled";
    case Status::UntrustedRead:return "safe old SAVE read route unconfirmed";
    case Status::InvalidPath:return "invalid backup path";
    case Status::CreateFailed:return "cannot create new backup";
    case Status::SourceReadFailed:return "old SAVE read error";
    case Status::SourceLength:return "old SAVE length mismatch";
    case Status::FileWrite:return "backup write error";
    case Status::FileSync:return "backup sync error";
    case Status::FileClose:return "backup close error";
    case Status::FileOpen:return "backup reopen error";
    case Status::FileRead:return "backup read error";
    case Status::FileLength:return "backup length or EOF mismatch";
    case Status::MetadataMismatch:return "backup identity mismatch";
    case Status::ContentMismatch:return "backup contents or CRC mismatch";
    case Status::ReceiptMismatch:return "no matching fresh backup receipt";
    }
    return "unknown backup status";
}
} // namespace b2se::save_backup
