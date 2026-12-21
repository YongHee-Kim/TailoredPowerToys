#include "GridLayout.h"

#include "JsonDoc.h"

#include <algorithm>
#include <utility>

namespace SettingsGui
{
    namespace
    {
        constexpr int kMinVolume = 0;
        constexpr int kMaxVolume = 100;
        constexpr double kMinLeftPanelWidth = 320.0;
        constexpr double kMaxLeftPanelWidth = 520.0;
    }

    GridSlots BuildDefaultGridOrder()
    {
        GridSlots grid{};
        const auto catalog = GetModuleCatalog();
        const size_t count = std::min(catalog.size(), grid.size());
        for (size_t i = 0; i < count; ++i)
        {
            grid[i] = std::wstring(catalog[i].settingsKey);
        }
        return grid;
    }

    void NormalizeGrid(GridSlots& grid)
    {
        const auto catalog = GetModuleCatalog();
        std::array<bool, kModuleCount> seen{};

        for (auto& slot : grid)
        {
            if (slot.empty())
            {
                continue;
            }

            const int catalogIndex = FindDefaultSlotIndex(slot);
            if (catalogIndex < 0 || catalogIndex >= kModuleCount || seen[static_cast<size_t>(catalogIndex)])
            {
                slot.clear();
                continue;
            }

            seen[static_cast<size_t>(catalogIndex)] = true;
        }

        size_t nextEmpty = 0;
        for (size_t catalogIndex = 0; catalogIndex < catalog.size() && catalogIndex < seen.size(); ++catalogIndex)
        {
            if (seen[catalogIndex])
            {
                continue;
            }

            while (nextEmpty < grid.size() && !grid[nextEmpty].empty())
            {
                ++nextEmpty;
            }
            if (nextEmpty >= grid.size())
            {
                break;
            }

            grid[nextEmpty] = std::wstring(catalog[catalogIndex].settingsKey);
            seen[catalogIndex] = true;
            ++nextEmpty;
        }
    }

    bool SwapGridSlots(GridSlots& grid, int a, int b) noexcept
    {
        if (a < 0 || a >= kGridSlotCount || b < 0 || b >= kGridSlotCount || a == b)
        {
            return false;
        }

        std::swap(grid[static_cast<size_t>(a)], grid[static_cast<size_t>(b)]);
        return true;
    }

    bool ResetSlotToDefault(GridSlots& grid, std::wstring_view settingsKey)
    {
        const int targetIndex = FindDefaultSlotIndex(settingsKey);
        if (targetIndex < 0 || targetIndex >= kGridSlotCount)
        {
            return false;
        }

        int currentIndex = -1;
        for (size_t i = 0; i < grid.size(); ++i)
        {
            if (grid[i] == settingsKey)
            {
                currentIndex = static_cast<int>(i);
                break;
            }
        }

        if (currentIndex < 0)
        {
            return false;
        }

        return SwapGridSlots(grid, currentIndex, targetIndex);
    }

    UiState ParseUiStateJson(std::string_view utf8Json)
    {
        UiState state{};

        JsonValue root;
        if (ParseJsonDocument(utf8Json, root) && root.type == JsonType::Object)
        {
            if (const JsonValue* gridNode = root.FindObjectField("grid");
                gridNode != nullptr && gridNode->type == JsonType::Array)
            {
                const size_t count = std::min(gridNode->arrayValue.size(), state.grid.size());
                for (size_t i = 0; i < count; ++i)
                {
                    if (gridNode->arrayValue[i].type == JsonType::String)
                    {
                        state.grid[i] = Utf8ToWide(gridNode->arrayValue[i].stringValue);
                    }
                }
            }

            if (const JsonValue* bootSplashNode = root.FindObjectField("bootSplash"); bootSplashNode != nullptr)
            {
                bool value = false;
                if (bootSplashNode->TryGetBool(value))
                {
                    state.bootSplash = value;
                }
            }

            if (const JsonValue* soundNode = root.FindObjectField("sound"); soundNode != nullptr)
            {
                bool value = false;
                if (soundNode->TryGetBool(value))
                {
                    state.sound = value;
                }
            }

            if (const JsonValue* volumeNode = root.FindObjectField("volume"); volumeNode != nullptr)
            {
                int64_t value = 0;
                if (volumeNode->TryGetInt64(value))
                {
                    state.volume = static_cast<int>(std::clamp<int64_t>(value, kMinVolume, kMaxVolume));
                }
            }

            if (const JsonValue* widthNode = root.FindObjectField("leftPanelWidth"); widthNode != nullptr)
            {
                double value = 0.0;
                if (widthNode->TryGetDouble(value))
                {
                    state.leftPanelWidth = static_cast<float>(std::clamp(value, kMinLeftPanelWidth, kMaxLeftPanelWidth));
                }
            }
        }

        NormalizeGrid(state.grid);
        return state;
    }

    std::string SerializeUiStateJson(const UiState& state)
    {
        GridSlots normalizedGrid = state.grid;
        NormalizeGrid(normalizedGrid);

        JsonValue gridArray = JsonValue::MakeArray();
        gridArray.arrayValue.reserve(normalizedGrid.size());
        for (const auto& key : normalizedGrid)
        {
            gridArray.arrayValue.push_back(JsonValue::MakeString(WideToUtf8(key)));
        }

        const int clampedVolume = std::clamp(state.volume, kMinVolume, kMaxVolume);
        const double clampedWidth = std::clamp(static_cast<double>(state.leftPanelWidth), kMinLeftPanelWidth, kMaxLeftPanelWidth);

        JsonValue root = JsonValue::MakeObject();
        root.SetObjectField("version", JsonValue::MakeInt(1));
        root.SetObjectField("palette", JsonValue::MakeString("overseer"));
        root.SetObjectField("scanlines", JsonValue::MakeBool(false));
        root.SetObjectField("grid", std::move(gridArray));
        root.SetObjectField("bootSplash", JsonValue::MakeBool(state.bootSplash));
        root.SetObjectField("sound", JsonValue::MakeBool(state.sound));
        root.SetObjectField("volume", JsonValue::MakeInt(clampedVolume));
        root.SetObjectField("leftPanelWidth", JsonValue::MakeDouble(clampedWidth));
        return SerializeJsonDocument(root);
    }
}
