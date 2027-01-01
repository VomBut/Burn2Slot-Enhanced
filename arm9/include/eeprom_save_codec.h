// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "diagnostics.h"
#include <algorithm>
#include <array>
#include <optional>
#include <vector>

// M06-05c / #222. Pure conversion of already identified EEPROM SAVE bytes.
// No request packets, Bus use, layout discovery, file I/O or restore authority.
// Callers must independently establish current protocol, geometry, layout,
// provenance and labels; complete but incorrectly labelled data cannot be
// distinguished here. These are memory representations, not new file formats.
namespace b2se::eeprom_save_codec {
constexpr size_t BlockBytes=8, DummySamples=4, ResponseSamples=68;
enum class Layout { Unknown, Blocks, Samples };
struct Mapping {
    SaveType kind=SaveType::Unknown; // exact EEPROM type, never inferred from length
    size_t bytes=0;
    Layout layout=Layout::Unknown;
    bool independentlyVerified=false;
};
struct Geometry { size_t blocks; unsigned addressBits; };
struct Location { size_t block, local; };
using Block=std::array<uint8_t,BlockBytes>;
using Response=std::array<uint16_t,ResponseSamples>;
using Bytes=std::vector<uint8_t>;

template<typename T> struct Part {
    size_t index;
    std::vector<T> data; // variable length to reject malformed supplied parts
};
using ByteParts=std::vector<Part<uint8_t>>;
using SampleParts=std::vector<Part<uint16_t>>;

// The 14-bit address field used by the existing 8 KiB protocol is NOT a
// 16384-block capacity: the independently specified payload has 1024 blocks.
inline std::optional<Geometry> geometry(const Mapping& m) {
    if(!m.independentlyVerified || (m.layout!=Layout::Blocks && m.layout!=Layout::Samples))
        return std::nullopt;
    if(m.kind==SaveType::Eeprom4K && m.bytes==512) return Geometry{64,6};
    if(m.kind==SaveType::Eeprom64K && m.bytes==8192) return Geometry{1024,14};
    return std::nullopt;
}
inline std::optional<Location> location(const Mapping& m,size_t offset) {
    if(!geometry(m) || offset>=m.bytes) return std::nullopt;
    return Location{offset/BlockBytes,offset%BlockBytes};
}
inline std::optional<size_t> logicalOffset(const Mapping& m,size_t block,size_t local) {
    auto g=geometry(m);
    if(!g || block>=g->blocks || local>=BlockBytes) return std::nullopt;
    return block*BlockBytes+local;
}

// Exactly one payload block -> canonical simulated response, NOT a command.
// Byte order is unchanged. The first four dummy samples and all high bits
// are zero in the canonical form. Only bit 0 of each subsequent sample holds
// one SAVE bit, MSB first (the readBlock/writeBlock payload order).
inline std::optional<Response> responseFromBlock(const uint8_t* data,size_t n) {
    if(!data || n!=BlockBytes) return std::nullopt;
    Response r{};
    for(size_t j=0;j<BlockBytes;++j)
        for(unsigned i=0;i<8;++i)
            r[DummySamples+j*8+i]=uint16_t((data[j]>>(7-i))&1);
    return r;
}
inline std::optional<Block> blockFromResponse(const uint16_t* samples,size_t n) {
    if(!samples || n!=ResponseSamples) return std::nullopt;
    Block b{};
    for(size_t j=0;j<BlockBytes;++j)
        for(unsigned i=0;i<8;++i)
            b[j]=uint8_t((b[j]<<1)|(samples[DummySamples+j*8+i]&1));
    return b;
}

// Slice one block from a complete, exact logical image; do not crop a
// larger file or pad a shorter one. All range checks precede pointer math.
inline std::optional<Block> blockAt(const Mapping& m,const Bytes& logical,size_t index) {
    auto offset=logicalOffset(m,index,0);
    if(!offset || logical.size()!=m.bytes) return std::nullopt;
    Block b{};
    std::copy_n(logical.data()+*offset,BlockBytes,b.data());
    return b;
}

namespace detail {
template<typename T,size_t N>
inline bool complete(const std::vector<Part<T>>& parts,size_t count) {
    if(parts.size()!=count) return false;
    for(size_t i=0;i<count;++i)
        if(parts[i].index!=i || parts[i].data.size()!=N) return false;
    return true;
}
}
inline std::optional<ByteParts> toBlocks(const Mapping& m,const Bytes& logical) {
    auto g=geometry(m);
    if(!g || m.layout!=Layout::Blocks || logical.size()!=m.bytes) return std::nullopt;
    ByteParts result;result.reserve(g->blocks);
    for(size_t i=0;i<g->blocks;++i) {
        const auto first=logical.begin()+i*BlockBytes;
        result.push_back({i,Bytes(first,first+BlockBytes)});
    }
    return result;
}
inline std::optional<SampleParts> toSamples(const Mapping& m,const Bytes& logical) {
    auto g=geometry(m);
    if(!g || m.layout!=Layout::Samples || logical.size()!=m.bytes) return std::nullopt;
    SampleParts result;result.reserve(g->blocks);
    for(size_t i=0;i<g->blocks;++i) {
        const auto r=responseFromBlock(logical.data()+i*BlockBytes,BlockBytes);
        if(!r) return std::nullopt;
        result.push_back({i,std::vector<uint16_t>(r->begin(),r->end())});
    }
    return result;
}
inline std::optional<Bytes> fromBlocks(const Mapping& m,const ByteParts& parts) {
    auto g=geometry(m);
    if(!g || m.layout!=Layout::Blocks || !detail::complete<uint8_t,BlockBytes>(parts,g->blocks))
        return std::nullopt;
    Bytes result;result.reserve(m.bytes);
    for(const auto& p:parts) result.insert(result.end(),p.data.begin(),p.data.end());
    return result;
}
inline std::optional<Bytes> fromSamples(const Mapping& m,const SampleParts& parts) {
    auto g=geometry(m);
    if(!g || m.layout!=Layout::Samples || !detail::complete<uint16_t,ResponseSamples>(parts,g->blocks))
        return std::nullopt;
    Bytes result;result.reserve(m.bytes);
    for(const auto& p:parts) {
        const auto b=blockFromResponse(p.data.data(),p.data.size());
        if(!b) return std::nullopt;
        result.insert(result.end(),b->begin(),b->end());
    }
    return result;
}
// Full image helpers validate every index/length and return no partial
// output on rejection. The full sample representation can use significant
// RAM; a future target integration should budget it or use block primitives.
} // namespace b2se::eeprom_save_codec
