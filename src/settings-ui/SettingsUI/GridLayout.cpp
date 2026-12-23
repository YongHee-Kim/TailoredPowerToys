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

    bool MoveGridSlot(GridSlots& grid, int from, int to) noexcept
    {
        if (from < 0 || from >= kGridSlotCount || to < 0 || to >= kGridSlotCount || from == to)
        {
            return false;
        }

        const auto first = grid.begin() + std::min(from, to);
        const auto last = grid.begin() + std::max(from, to) + 1;
        std::rotate(first, from < to ? first + 1 : last - 1, last);
        return true;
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

        JsonValue root = JsonValue::MakeObject();
        root.SetObjectField("version", JsonValue::MakeInt(1));
        root.SetObjectField("palette", JsonValue::MakeString("overseer"));
        root.SetObjectField("scanlines", JsonValue::MakeBool(false));
        root.SetObjectField("grid", std::move(gridArray));
        root.SetObjectField("bootSplash", JsonValue::MakeBool(state.bootSplash));
        root.SetObjectField("sound", JsonValue::MakeBool(state.sound));
        root.SetObjectField("volume", JsonValue::MakeInt(clampedVolume));
        return SerializeJsonDocument(root);
    }
}
