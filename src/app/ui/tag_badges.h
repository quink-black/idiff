#ifndef IDIFF_APP_UI_TAG_BADGES_H
#define IDIFF_APP_UI_TAG_BADGES_H

#include <imgui.h>
#include <cstdint>
#include <string_view>

namespace idiff {

// Opaque muted fills paired with dark ink, independent of the current theme.
inline constexpr ImU32 badge_palette[] = {
    IM_COL32(226, 163, 172, 255), IM_COL32(223, 187, 129, 255),
    IM_COL32(146, 202, 182, 255), IM_COL32(155, 192, 228, 255),
    IM_COL32(191, 170, 223, 255), IM_COL32(187, 203, 143, 255),
    IM_COL32(227, 177, 147, 255), IM_COL32(147, 204, 211, 255),
    IM_COL32(212, 171, 206, 255),
};

constexpr ImU32 number_badge_color(int number) {
    return badge_palette[number - 1]; // ImageTags numbers are 1..9.
}

constexpr ImU32 text_badge_color(std::string_view label) {
    // FNV-1a on UTF-8 bytes; unsigned overflow is intentional.
    std::uint32_t hash = 2166136261u;
    for (unsigned char byte : label) hash = (hash ^ byte) * 16777619u;
    return badge_palette[hash % IM_ARRAYSIZE(badge_palette)];
}

} // namespace idiff

#endif // IDIFF_APP_UI_TAG_BADGES_H
