// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

// M06-05b / #220. Data-cluster estimate only; no I/O, reservation, deletion,
// SAVE identification or authorization to write. The future producer must
// independently establish the filesystem geometry and current free space.
namespace b2se::backup_space {
constexpr uint64_t B2svHeaderBytes=188; // B2SV v1, save_backup.h/.cpp
constexpr uint64_t B2svTrailerBytes=4;  // payload CRC32
constexpr uint64_t MaxSaveBytes=128u*1024;
constexpr uint64_t MaxPreparedRomBytes=32u*1024*1024;

enum class Status {
    UnknownInputs, InvalidInput, Overflow, UnknownFree,
    Insufficient, Enough, NoNewFiles
};
struct Input {
    // nullopt = unknown. Zero = caller explicitly planned no such file;
    // in particular it must NOT be inferred from the new game's None/0.
    std::optional<uint64_t> savePayloadBytes;
    std::optional<uint64_t> preparedRomBytes;
    // Confirmed allocation-unit length, not physical sector length.
    std::optional<uint64_t> clusterBytes;
    // Current NET free bytes on that same volume, already excluding every
    // existing allocation. nullopt = no trustworthy measurement; 0 is real.
    std::optional<uint64_t> freeBytes;
    // Logical lengths of tracked files that must remain (original ROM,
    // existing backups, partial files, etc.). Estimated separately for
    // reporting peak tracked occupancy. They are NOT subtracted from net free
    // again and are never considered reclaimable. Empty list = none tracked.
    std::vector<uint64_t> retainedFileBytes;
};
struct Result {
    Status status=Status::UnknownInputs;
    uint64_t saveContainerBytes=0;
    uint64_t saveAllocatedBytes=0;
    uint64_t romAllocatedBytes=0;
    uint64_t retainedAllocatedBytes=0;
    uint64_t additionalBytes=0;
    uint64_t trackedPeakBytes=0;
    std::optional<uint64_t> usableFreeBytes;
    std::optional<uint64_t> shortfallBytes;
};

namespace detail {
inline bool add(uint64_t a,uint64_t b,uint64_t& out){
    if(b>std::numeric_limits<uint64_t>::max()-a)return false;
    out=a+b;return true;
}
inline bool roundUp(uint64_t bytes,uint64_t cluster,uint64_t& out){
    // Called only with a validated nonzero cluster. Avoid bytes+cluster-1:
    // even an already aligned value near UINT64_MAX must not wrap.
    const auto rest=bytes%cluster;
    return add(bytes,rest?cluster-rest:0,out);
}
inline bool powerOfTwo(uint64_t n){return n&&!(n&(n-1));}
inline Result failure(Status s){Result r;r.status=s;return r;}
}

// The union of payload lengths accepted by the B2SV v1 writer is the powers
// of two from 256 B through 128 KiB. This does not establish the type-specific
// legality, compatibility, or old-save identity. A prepared image's final
// logical length is supplied AFTER its layout is planned, not the input ROM's
// length unless they are known to be equal.
//
// Each newly created file is rounded independently. Tracked existing files
// use the same estimate. Directory growth, FAT metadata, preallocation,
// quotas, concurrent changes and actual I/O failure are not guaranteed by
// the estimate. Enough means the known free data clusters cover this plan,
// not that the transaction will succeed or that a cartridge may be written.
inline Result plan(const Input& in){
    if(!in.savePayloadBytes||!in.preparedRomBytes||!in.clusterBytes)
        return detail::failure(Status::UnknownInputs);
    const auto save=*in.savePayloadBytes,rom=*in.preparedRomBytes,cluster=*in.clusterBytes;
    if((save&&(save<256||save>MaxSaveBytes||!detail::powerOfTwo(save)))||
       rom>MaxPreparedRomBytes||cluster<512||!detail::powerOfTwo(cluster))
        return detail::failure(Status::InvalidInput);

    Result r;
    if(save&&!detail::add(save,B2svHeaderBytes+B2svTrailerBytes,r.saveContainerBytes))
        return detail::failure(Status::Overflow);
    if(!detail::roundUp(r.saveContainerBytes,cluster,r.saveAllocatedBytes)||
       !detail::roundUp(rom,cluster,r.romAllocatedBytes)||
       !detail::add(r.saveAllocatedBytes,r.romAllocatedBytes,r.additionalBytes))
        return detail::failure(Status::Overflow);
    for(auto bytes:in.retainedFileBytes){
        uint64_t allocated=0;
        if(!detail::roundUp(bytes,cluster,allocated)||
           !detail::add(r.retainedAllocatedBytes,allocated,r.retainedAllocatedBytes))
            return detail::failure(Status::Overflow);
    }
    if(!detail::add(r.retainedAllocatedBytes,r.additionalBytes,r.trackedPeakBytes))
        return detail::failure(Status::Overflow);

    if(!in.freeBytes){r.status=Status::UnknownFree;return r;}
    // Only whole data clusters can be spent, even if a provider reports a
    // non-multiple. Rounding free UP would announce a false sufficient result.
    r.usableFreeBytes=*in.freeBytes-(*in.freeBytes%cluster);
    const auto free=*r.usableFreeBytes;
    r.shortfallBytes=r.additionalBytes>free?r.additionalBytes-free:0;
    r.status=!r.additionalBytes?Status::NoNewFiles:
             (*r.shortfallBytes?Status::Insufficient:Status::Enough);
    return r;
}
} // namespace b2se::backup_space
