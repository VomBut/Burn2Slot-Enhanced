// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

// M06-05a-09. Actual file transaction over an independently established,
// read-only old SAVE window. No discovery, destructive bus commands, restore,
// or authorization to write ROM/SAVE. #88 must bind the trusted reader,
// current identity and backup prerequisite to the first dangerous operation.
namespace b2se::save_backup {
enum class Medium : uint32_t { Unknown, Separate, BatterylessNor, None };
enum class Payload : uint32_t { Unknown, Sram, Flash, Eeprom, None };
struct Identity {
    uint32_t romCrc = 0, romBytes = 0;
    Medium medium = Medium::Unknown;
    Payload payload = Payload::Unknown;
    uint32_t bytes = 0;
    std::string profile, layout; // exact board and versioned encoding/bank/slot mapping
};
struct Attempt {
    Identity old{};
    uint64_t session = 0, generation = 0, operation = 0; // non-reused tokens
    bool safeRead = false, oldNoSaveProven = false;
};
enum class Status {
    Verified, NoOldSave, InvalidIdentity, Stale, UntrustedRead, InvalidPath,
    CreateFailed, SourceReadFailed, SourceLength, FileWrite, FileSync, FileClose,
    FileOpen, FileRead, FileLength, MetadataMismatch, ContentMismatch, ReceiptMismatch
};
inline bool prerequisitePassed(Status s) {
    return s == Status::Verified || s == Status::NoOldSave;
}
const char* statusText(Status s);

// Current must independently bind the exact old identity, medium, layout,
// insertion, generation and operation; cancellation/errors revoke it. The
// logical read window returns exact requested bytes, 0 at EOF, or <0 error.
// It must never access the physical bus beyond the verified window, probe
// to guess a protocol, or issue destructive commands. No write API here.
class ReadOnlySource {
public:
    virtual bool current(const Attempt&) = 0;
    virtual std::ptrdiff_t readAt(uint32_t offset, uint8_t* data, size_t count) = 0;
    virtual ~ReadOnlySource() = default;
};
class FileOps {
public:
    virtual int createExclusive(const char* path) = 0;
    virtual int openRead(const char* path) = 0;
    virtual std::ptrdiff_t write(int fd, const uint8_t*, size_t) = 0;
    virtual std::ptrdiff_t read(int fd, uint8_t*, size_t) = 0;
    virtual bool sync(int fd) = 0;
    virtual bool close(int fd) = 0;
    virtual ~FileOps() = default;
};
// Uses the same O_EXCL/fsync/close/readback pattern as B2S TXT reports.
// Host verification is not evidence of FAT/DLDI power-loss durability.
class PosixFiles : public FileOps {
public:
    int createExclusive(const char*) override;
    int openRead(const char*) override;
    std::ptrdiff_t write(int, const uint8_t*, size_t) override;
    std::ptrdiff_t read(int, uint8_t*, size_t) override;
    bool sync(int) override;
    bool close(int) override;
};
struct CaptureResult;
class Receipt {
    bool valid_ = false;
    Attempt attempt_{};
    std::string path_;
    uint32_t crc_ = 0;
    friend CaptureResult capture(FileOps&, ReadOnlySource&, const Attempt&, const std::string&);
    friend Status verifyPrerequisite(FileOps&, ReadOnlySource&, const Attempt&, const Receipt*);
public:
    // File integrity only, after the live SRAM has been modified. Never
    // substitutes for verifyPrerequisite or authorizes an initial write.
    bool storedIntact(FileOps&) const;
    bool valid() const { return valid_; }
    const std::string& path() const { return path_; }
    uint32_t crc() const { return crc_; }
};
struct CaptureResult { Status status; Receipt receipt{}; };

// B2SV container, not a raw .sav: 188-byte versioned LE header, exact
// payload, little-endian CRC32 trailer, EOF. Header is independently
// regenerated from the attempt and compared byte-for-byte when reopened.
// Caller supplies a new FAT 8.3 path (.BAK suggested), no clobber; a failed
// partial is kept and cannot be reused. A receipt exists only after fsync,
// close, reopen, metadata/CRC/EOF and exact comparison to the current source.
CaptureResult capture(FileOps&, ReadOnlySource&, const Attempt&, const std::string& path);
// Immediately before the FIRST destructive action, re-open the receipt,
// verify metadata, CRC, EOF and current source bytes again. No-old-SAVE
// is a separate independently proven condition about the OLD game; never
// inferred from the new game's None or blank bytes. This is a prerequisite
// only; caller must apply all remaining safety gates and prevent concurrent
// cart/SD changes until consumption. Not a reusable write permit.
Status verifyPrerequisite(FileOps&, ReadOnlySource&, const Attempt&, const Receipt*);
} // namespace b2se::save_backup
