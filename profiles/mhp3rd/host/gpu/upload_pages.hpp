#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

namespace mhp3rd::gpu {

// Temporary staging for texture bursts beyond the persistent frame ring.
// Each page belongs to its frame slot until the GPU signals its fence.
template <class Staging> struct UploadPage {
    Staging staging{};
    std::uint64_t size{};
    std::uint64_t used{};
};

template <class Staging, class Allocate>
Staging *reserve_upload(
    std::vector<UploadPage<Staging>> &pages, std::uint64_t bytes, std::uint64_t &offset, bool pack, Allocate allocate) {
    constexpr std::uint64_t page_size = 1024u * 1024u;
    if (pack && !pages.empty()) {
        auto &page = pages.back();
        const auto padding = (16u - page.used % 16u) % 16u;
        const auto available = page.size - page.used;
        if (available >= padding && bytes <= available - padding) {
            offset = page.used + padding;
            page.used = offset + bytes;
            return &page.staging;
        }
    }

    auto &page = pages.emplace_back();
    page.size = pack ? std::max(bytes, page_size) : bytes;
    if (!allocate(page.size, page.staging)) {
        // Keep small uploads working on devices with limited host-visible memory.
        if (page.size == bytes || !allocate(bytes, page.staging)) {
            pages.pop_back();
            return nullptr;
        }
        page.size = bytes;
    }
    page.used = bytes;
    offset = 0;
    return &page.staging;
}

} // namespace mhp3rd::gpu
