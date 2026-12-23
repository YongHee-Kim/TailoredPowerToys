#pragma once

#include "ModuleCatalog.h"

#include <array>
#include <string>
#include <string_view>

namespace SettingsGui
{
    // The order of the module list, saved as "grid" in ui_state.json. Unused slots are empty.
    inline constexpr int kGridSlotCount = 16;

    using GridSlots = std::array<std::wstring, kGridSlotCount>;

    struct UiState
    {
        GridSlots grid;
        bool bootSplash = false;
        bool sound = true;
        int volume = 50;
    };

    GridSlots BuildDefaultGridOrder();
    void NormalizeGrid(GridSlots& grid);
    // Moves the module at `from` to `to` and shifts the ones in between.
    bool MoveGridSlot(GridSlots& grid, int from, int to) noexcept;

    UiState ParseUiStateJson(std::string_view utf8Json);
    std::string SerializeUiStateJson(const UiState& state);
}
