#pragma once

#include "ModuleCatalog.h"

#include <array>
#include <string>
#include <string_view>

namespace SettingsGui
{
    inline constexpr int kGridRows = 4;
    inline constexpr int kGridCols = 4;
    inline constexpr int kGridSlotCount = 16;

    using GridSlots = std::array<std::wstring, kGridSlotCount>;

    struct UiState
    {
        GridSlots grid;
        bool bootSplash = false;
        bool sound = true;
        int volume = 50;
        float leftPanelWidth = 420.0f;
    };

    GridSlots BuildDefaultGridOrder();
    void NormalizeGrid(GridSlots& grid);
    bool SwapGridSlots(GridSlots& grid, int a, int b) noexcept;
    bool ResetSlotToDefault(GridSlots& grid, std::wstring_view settingsKey);

    UiState ParseUiStateJson(std::string_view utf8Json);
    std::string SerializeUiStateJson(const UiState& state);
}
