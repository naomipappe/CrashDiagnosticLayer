// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <charconv>
#include <cstdint>
#include <optional>
#include <string_view>

namespace crash_diagnostic_layer {
// Only the exact reserved spelling and an unsigned decimal uint64 are metadata.
inline std::optional<uint64_t> ParseGfxrBlockLabel(const char* name) {
    if (!name) return std::nullopt;
    std::string_view text(name);
    constexpr std::string_view prefix = "GFXR:block_index=";
    if (text.substr(0, prefix.size()) != prefix) return std::nullopt;
    text.remove_prefix(prefix.size());
    if (text.empty() || text.front() < '0' || text.front() > '9') return std::nullopt;
    uint64_t value = 0;
    auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size()) return std::nullopt;
    return value;
}
}  // namespace crash_diagnostic_layer
