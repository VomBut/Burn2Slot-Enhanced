// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>

// M06-08 (#253, contract #121). Pure range policy, NOT a comparison,
// SAVE validator, geometry detector or write gate. No device/file access.
// Upstream must independently verify the prepared image, target, touched
// extent and slot manifest and provide live evidence at every call.
// The manifest must not originate from the receipt under examination.
// All caller-owned views must remain readable and stable for this call.
namespace b2se::adapted_compare {
constexpr uint32_t MaxImage = 32u * 1024u * 1024u;
enum class Mode { Verify, BeforePlay, AfterPlay };
enum class Decision {
    Invalid, Exact, MutableSlot, Split
    // MutableSlot is a classification only, never SAVE persistence PASS.
    // Split requires smaller queries (or exact checking of the whole span).
};
struct Range {
    uint32_t start = 0, length = 0;
};
struct Image {
    uint32_t length = 0;
    std::array<uint8_t, 32> sha256{};
    uint64_t transform = 0;
    bool verified = false;
};
struct Target {
    uint64_t identity = 0, session = 0, generation = 0, geometry = 0;
    uint32_t capacity = 0, touchedExtent = 0;
    bool current = false;
};
// Slots are canonical, sorted half-open byte intervals INSIDE the image;
// FF padding through the verified touched extent remains exact.
// No layout may mask the entire image, even when padding exists.
struct Layout {
    uint64_t version = 0;
    const Range* slots = nullptr;
    uint32_t count = 0;
};
struct Receipt {
    uint32_t schema = 0;
    bool complete = false;
    Image image{};
    Target target{};
    Layout layout{};
};
inline bool fits(Range r, uint32_t limit) {
    return r.length && r.start < limit && r.length <= limit - r.start;
}
inline bool validImageTarget(const Image& image, const Target& target) {
    // The verified SHA-256 is supplied, not calculated here. All-zero
    // digest is rejected as absent evidence (conservative sentinel).
    bool digest = false;
    for (uint8_t byte : image.sha256) digest |= byte != 0;
    return image.verified && image.transform && digest && image.length &&
           target.current && target.identity && target.session && target.geometry &&
           image.length <= target.touchedExtent &&
           target.touchedExtent <= target.capacity && target.capacity <= MaxImage;
}
inline bool validLayout(const Layout* layout, uint32_t size) {
    if (!layout || !layout->version || layout->count >= size ||
        (layout->count && !layout->slots)) return false;
    uint32_t end = 0, total = 0;
    for (uint32_t i = 0; i < layout->count; ++i) {
        const auto slot = layout->slots[i];
        if (!fits(slot, size) || slot.start < end) return false;
        end = slot.start + slot.length;
        // Disjoint bounded intervals imply total <= size, no overflow.
        total += slot.length;
    }
    return total < size;
}
inline bool same(const Image& a, const Image& b) {
    return a.length == b.length && a.sha256 == b.sha256 &&
           a.transform == b.transform && a.verified == b.verified;
}
inline bool same(const Target& a, const Target& b) {
    return a.identity == b.identity && a.session == b.session &&
           a.generation == b.generation && a.geometry == b.geometry &&
           a.capacity == b.capacity && a.touchedExtent == b.touchedExtent &&
           a.current == b.current;
}
inline bool same(const Layout& a, const Layout& b) {
    if (a.version != b.version || a.count != b.count ||
        (a.count && (!a.slots || !b.slots))) return false;
    for (uint32_t i = 0; i < a.count; ++i)
        if (a.slots[i].start != b.slots[i].start ||
            a.slots[i].length != b.slots[i].length) return false;
    return true;
}
// firstPlayConfirmed is independent current evidence for this exact
// image/target/session/generation; never derive it from the receipt, a
// modified byte or the requested mode. In Verify/BeforePlay no layout
// or receipt can create an exception. AfterPlay rejects missing evidence.
inline Decision classify(Mode mode, const Image& image, const Target& target,
                         bool firstPlayConfirmed, const Layout* trusted,
                         const Receipt* receipt, Range query) {
    if (!validImageTarget(image, target) || !fits(query, target.touchedExtent))
        return Decision::Invalid;
    if (mode == Mode::Verify || mode == Mode::BeforePlay) return Decision::Exact;
    if (mode != Mode::AfterPlay || !firstPlayConfirmed ||
        !validLayout(trusted, image.length) || !receipt ||
        receipt->schema != 1 || !receipt->complete ||
        !same(receipt->image, image) || !same(receipt->target, target) ||
        !same(receipt->layout, *trusted)) return Decision::Invalid;

    const uint32_t end = query.start + query.length;
    for (uint32_t i = 0; i < trusted->count; ++i) {
        const auto slot = trusted->slots[i];
        const uint32_t slotEnd = slot.start + slot.length;
        if (slotEnd <= query.start) continue;
        if (slot.start >= end) break;
        if (query.start >= slot.start && end <= slotEnd)
            return Decision::MutableSlot;
        // Crossing even adjacent slots requires a split; no widening.
        return Decision::Split;
    }
    return Decision::Exact;
}
} // namespace b2se::adapted_compare
