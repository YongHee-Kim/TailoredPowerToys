#pragma once

#include <algorithm>
#include <cstddef>
#include <span>
#include <vector>

// Sizes and column layout shared by the settings window and the Shortcut Guide, so the two keep the same look.
namespace SettingsGui::Panel
{
    // Logical pixels, scaled by the monitor DPI.
    inline constexpr float kHeaderHeight = 48.0f;
    inline constexpr float kFooterHeight = 36.0f;
    inline constexpr float kRailWidth = 232.0f;
    inline constexpr float kRailItemHeight = 32.0f;
    inline constexpr float kSearchWidth = 420.0f;
    inline constexpr float kBodyPaddingX = 18.0f;
    inline constexpr float kBodyPaddingY = 14.0f;
    inline constexpr float kMinColumnWidth = 290.0f;
    inline constexpr float kColumnGap = 28.0f;
    inline constexpr int kMaxColumns = 3;
    inline constexpr float kHeadingSize = 21.0f;
    inline constexpr float kHeadingHeight = kHeadingSize + 11.0f;
    inline constexpr float kHeadingGap = 18.0f;
    inline constexpr float kRowHeight = 30.0f;
    inline constexpr float kKeyHeight = 23.0f;
    inline constexpr float kKeyGap = 3.0f;
    inline constexpr float kMinNameWidth = 90.0f;
    inline constexpr float kDialogWidth = 640.0f;
    inline constexpr float kDialogButtonWidth = 120.0f; // At least. A longer label makes the button wider.

    // Opacity of something that can't be used. For something that is only off, use offAlpha of the palette.
    inline constexpr float kUnavailableAlpha = 0.45f;

    struct FlowItem
    {
        float height = 0.0f;
        float gapBefore = 0.0f; // Not used at the top of a column.
        bool heading = false;
    };

    struct FlowPlacement
    {
        size_t item = 0;
        int column = 0;
        float y = 0.0f;
    };

    struct Flow
    {
        std::vector<FlowPlacement> placements;
        float height = 0.0f;
    };

    // How many columns fit in `available` pixels. The minimum width and gap are in pixels too.
    constexpr int CountColumns(float available, float minColumnWidth, float gap) noexcept
    {
        return std::clamp(static_cast<int>((available + gap) / (minColumnWidth + gap)), 1, kMaxColumns);
    }

    // Fills columns top to bottom, as evenly as possible, without leaving a heading alone at the end of a column.
    // A section that continues in the next column repeats its heading there.
    inline Flow FlowColumns(std::span<const FlowItem> items, int columns)
    {
        const auto tryHeight = [&](float maxHeight, Flow& flow) {
            flow.placements.clear();
            flow.height = 0.0f;
            int column = 0;
            float y = 0.0f;
            size_t heading = items.size();
            const auto place = [&](size_t item) {
                flow.placements.push_back({ item, column, y });
                y += items[item].height;
                flow.height = std::max(flow.height, y);
            };
            for (size_t i = 0; i < items.size(); ++i)
            {
                const float before = y > 0.0f ? items[i].gapBefore : 0.0f;
                const float together = items[i].height + (items[i].heading && i + 1 < items.size() ? items[i + 1].height : 0.0f);
                if (y > 0.0f && y + before + together > maxHeight)
                {
                    if (++column >= columns)
                    {
                        return false;
                    }
                    y = 0.0f;
                    if (heading < items.size() && !items[i].heading)
                    {
                        place(heading);
                    }
                }
                else
                {
                    y += before;
                }
                if (items[i].heading)
                {
                    heading = i;
                }
                place(i);
            }
            return true;
        };

        float total = 0.0f;
        for (const FlowItem& item : items)
        {
            total += item.height + item.gapBefore;
        }

        Flow flow;
        float low = total / static_cast<float>(std::max(1, columns));
        float high = total + 1.0f;
        for (int i = 0; i < 16 && high - low > 1.0f; ++i)
        {
            const float middle = (low + high) * 0.5f;
            (tryHeight(middle, flow) ? high : low) = middle;
        }
        tryHeight(high, flow);
        return flow;
    }
}
