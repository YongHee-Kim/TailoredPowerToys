#include "pch.h"

#include "Views/Widgets.h"
#include "PanelLayout.h"
#include "Theme.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>

namespace SettingsGui::Views::Widgets
{
    namespace
    {
        float KeycapWidth(const std::string& key, float scale)
        {
            return std::max(Panel::kKeyHeight * scale, ImGui::CalcTextSize(key.c_str()).x + 12.0f * scale);
        }
    }

    std::string Ellipsize(const std::string& text, float maxWidth)
    {
        if (ImGui::CalcTextSize(text.c_str()).x <= maxWidth)
        {
            return text;
        }
        std::string shortened = text;
        while (!shortened.empty())
        {
            // Remove one whole UTF-8 character.
            while (shortened.size() > 1 && (static_cast<unsigned char>(shortened.back()) & 0xC0U) == 0x80U)
            {
                shortened.pop_back();
            }
            shortened.pop_back();
            if (ImGui::CalcTextSize((shortened + "...").c_str()).x <= maxWidth)
            {
                break;
            }
        }
        return shortened + "...";
    }

    float SwitchWidth(float scale) noexcept
    {
        return std::floor(24.0f * scale);
    }

    float SwitchHeight(float scale) noexcept
    {
        return std::floor(14.0f * scale);
    }

    void DrawSwitch(ImDrawList* dl, const ImVec2& pos, float scale, bool on, float alpha)
    {
        const auto& p = Theme::GetOverseerPalette();
        const float height = SwitchHeight(scale);
        const ImVec2 end(pos.x + SwitchWidth(scale), pos.y + height);
        const float inset = std::max(1.0f, std::floor(3.0f * scale));
        const float knob = height - inset * 2.0f;
        const float knobX = on ? end.x - inset - knob * 1.25f : pos.x + inset;
        if (on)
        {
            dl->AddRectFilled(pos, end, Theme::ToU32(p.accentFill, alpha), 2.0f * scale);
            dl->AddRect(pos, end, Theme::ToU32(p.accentEdge, alpha), 2.0f * scale, 0, 1.0f * scale);
        }
        else
        {
            dl->AddRect(pos, end, Theme::ToU32(p.fgMid, alpha * 0.7f), 2.0f * scale, 0, 1.0f * scale);
        }
        dl->AddRectFilled(
            ImVec2(knobX, pos.y + inset),
            ImVec2(knobX + knob * 1.25f, pos.y + inset + knob),
            Theme::ToU32(on ? p.onAccent : p.fgMid, alpha),
            1.0f * scale);
    }

    bool Switch(const char* label, bool* value, float scale)
    {
        const auto& p = Theme::GetOverseerPalette();
        const ImVec2 textSize = ImGui::CalcTextSize(label, nullptr, true);
        const float pad = std::floor(6.0f * scale);
        const float height = ImGui::GetFrameHeight();
        const ImVec2 start = ImGui::GetCursorScreenPos();
        const ImVec2 size(SwitchWidth(scale) + textSize.x + pad * 3.0f, height);
        const bool clicked = ImGui::InvisibleButton(label, size, ImGuiButtonFlags_EnableNav);
        if (clicked)
        {
            *value = !*value;
        }
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float alpha = ImGui::GetStyle().Alpha;
        if (ImGui::IsItemHovered() || (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible))
        {
            dl->AddRectFilled(start, ImVec2(start.x + size.x, start.y + size.y), Theme::ToU32(p.bgRaised, alpha), 2.0f * scale);
        }
        DrawSwitch(dl, ImVec2(start.x + pad, start.y + std::floor((height - SwitchHeight(scale)) * 0.5f)), scale, *value, alpha);
        dl->AddText(
            ImVec2(start.x + SwitchWidth(scale) + pad * 2.0f, start.y + std::floor((height - textSize.y) * 0.5f)),
            Theme::ToU32(*value ? p.fgHot : p.fgMid, alpha),
            label,
            std::strstr(label, "##"));
        return clicked;
    }

    bool SwitchRow(const char* label, bool* value, float scale)
    {
        const auto& p = Theme::GetOverseerPalette();
        const float pad = std::floor(6.0f * scale);
        const float height = ImGui::GetFrameHeight();
        const ImVec2 start = ImGui::GetCursorScreenPos();
        const ImVec2 size(std::max(1.0f, ImGui::GetContentRegionAvail().x), height);
        const bool clicked = ImGui::InvisibleButton(label, size, ImGuiButtonFlags_EnableNav);
        if (clicked)
        {
            *value = !*value;
        }
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float alpha = ImGui::GetStyle().Alpha;
        const ImVec2 end(start.x + size.x, start.y + size.y);
        if (ImGui::IsItemHovered() || (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible))
        {
            dl->AddRectFilled(ImVec2(start.x - pad, start.y), ImVec2(end.x + pad, end.y), Theme::ToU32(p.bgRaised, alpha), 2.0f * scale);
        }
        const std::string name(label, std::strstr(label, "##") != nullptr ? std::strstr(label, "##") : label + std::strlen(label));
        const float switchX = end.x - SwitchWidth(scale);
        dl->AddText(
            ImVec2(start.x, start.y + std::floor((height - ImGui::GetFontSize()) * 0.5f)),
            Theme::ToU32(*value ? p.fgHot : p.fgMid, alpha),
            Ellipsize(name, switchX - start.x - pad).c_str());
        DrawSwitch(dl, ImVec2(switchX, start.y + std::floor((height - SwitchHeight(scale)) * 0.5f)), scale, *value, alpha);
        return clicked;
    }

    bool Slider(const char* id, int* value, int low, int high, float width, float scale)
    {
        // ImGui moves the value. The track and the grab are drawn here, because ImGui can't fill the track.
        const ImVec4 clear{};
        for (const ImGuiCol color : { ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive, ImGuiCol_SliderGrab, ImGuiCol_SliderGrabActive, ImGuiCol_Border })
        {
            ImGui::PushStyleColor(color, clear);
        }
        const float grabWidth = std::floor(10.0f * scale);
        ImGui::PushStyleVar(ImGuiStyleVar_GrabMinSize, grabWidth);
        ImGui::SetNextItemWidth(width);
        const bool changed = ImGui::SliderInt(id, value, low, high, "", ImGuiSliderFlags_AlwaysClamp);
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(6);

        const auto& p = Theme::GetOverseerPalette();
        const float alpha = ImGui::GetStyle().Alpha;
        const ImVec2 min = ImGui::GetItemRectMin();
        const ImVec2 max = ImGui::GetItemRectMax();
        const float middle = std::floor((min.y + max.y) * 0.5f);
        const float half = std::floor(3.0f * scale);
        const float fraction = high > low ? std::clamp(static_cast<float>(*value - low) / static_cast<float>(high - low), 0.0f, 1.0f) : 0.0f;
        const float x = min.x + grabWidth * 0.5f + (max.x - min.x - grabWidth) * fraction;
        const bool lit = ImGui::IsItemHovered() || ImGui::IsItemActive() || (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(ImVec2(min.x, middle - half), ImVec2(max.x, middle + half), Theme::ToU32(p.bgRaised, alpha), 2.0f * scale);
        dl->AddRect(ImVec2(min.x, middle - half), ImVec2(max.x, middle + half), Theme::ToU32(lit ? p.fgMid : p.lineDim, alpha), 2.0f * scale, 0, 1.0f * scale);
        dl->AddRectFilled(ImVec2(min.x, middle - half), ImVec2(x, middle + half), Theme::ToU32(p.accentFill, alpha), 2.0f * scale);
        dl->AddRect(ImVec2(min.x, middle - half), ImVec2(x, middle + half), Theme::ToU32(p.accentEdge, alpha), 2.0f * scale, 0, 1.0f * scale);
        const float grabHalf = std::floor(8.0f * scale);
        dl->AddRectFilled(
            ImVec2(std::floor(x - grabWidth * 0.5f), middle - grabHalf),
            ImVec2(std::floor(x + grabWidth * 0.5f), middle + grabHalf),
            Theme::ToU32(p.fgHot, alpha),
            2.0f * scale);
        return changed;
    }

    void Hint(const char* text)
    {
        ImGui::PushStyleColor(ImGuiCol_Text, Theme::GetOverseerPalette().fgMid);
        ImGui::TextWrapped("%s", text);
        ImGui::PopStyleColor();
    }

    bool SmallButton(const char* label)
    {
        const ImVec2 padding = ImGui::GetStyle().FramePadding;
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(padding.x, std::floor(padding.y * 0.5f)));
        const bool clicked = ImGui::Button(label);
        ImGui::PopStyleVar();
        return clicked;
    }

    bool ToggleButton(const char* label, bool on, const ImVec2& size)
    {
        const auto& p = Theme::GetOverseerPalette();
        if (on)
        {
            ImGui::PushStyleColor(ImGuiCol_Button, Theme::WithAlpha(p.fgPrimary, 0.16f));
            ImGui::PushStyleColor(ImGuiCol_Border, p.fgPrimary);
        }
        const bool clicked = ImGui::Button(label, size);
        if (on)
        {
            ImGui::PopStyleColor(2);
        }
        return clicked;
    }

    float TagWidth(const char* text, float scale)
    {
        return ImGui::CalcTextSize(text).x + std::floor(6.0f * scale) * 2.0f;
    }

    void Tag(const char* text, float scale)
    {
        const auto& p = Theme::GetOverseerPalette();
        const float pad = std::floor(6.0f * scale);
        const float overhang = std::floor(2.0f * scale);
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + pad);
        ImGui::PushStyleColor(ImGuiCol_Text, p.fgMid);
        ImGui::TextUnformatted(text); // Follows the text baseline of the line.
        ImGui::PopStyleColor();
        const ImVec2 min = ImGui::GetItemRectMin();
        const ImVec2 max = ImGui::GetItemRectMax();
        ImGui::GetWindowDrawList()->AddRect(
            ImVec2(min.x - pad, min.y - overhang),
            ImVec2(max.x + pad, max.y + overhang),
            Theme::ToU32(p.lineDim, ImGui::GetStyle().Alpha),
            2.0f * scale,
            0,
            1.0f * scale);
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::Dummy(ImVec2(pad, 1.0f));
    }

    void SectionHeading(ImFont* displayFont, const char* text, float scale)
    {
        const auto& p = Theme::GetOverseerPalette();
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const float width = ImGui::GetContentRegionAvail().x;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImGui::PushFont(displayFont, Panel::kHeadingSize);
        dl->AddText(pos, Theme::ToU32(p.fgPrimary), Ellipsize(text, width).c_str());
        ImGui::PopFont();
        const float lineY = std::floor(pos.y + (Panel::kHeadingSize + 5.0f) * scale);
        dl->AddLine(ImVec2(pos.x, lineY), ImVec2(pos.x + width, lineY), Theme::ToU32(p.lineDim), 1.0f * scale);
        ImGui::Dummy(ImVec2(width, std::floor((Panel::kHeadingSize + 6.0f) * scale)));
    }

    void DetailRow(const char* label, const std::string& value, float labelWidth)
    {
        const auto& p = Theme::GetOverseerPalette();
        const float x = ImGui::GetCursorPosX();
        ImGui::PushStyleColor(ImGuiCol_Text, p.fgMid);
        ImGui::TextUnformatted(label);
        ImGui::PopStyleColor();
        ImGui::SameLine();
        ImGui::SetCursorPosX(x + labelWidth); // SameLine(x) counts differently inside a group.
        ImGui::TextWrapped("%s", value.c_str());
    }

    bool BeginDialog(const char* id, float scale)
    {
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        const float width = std::floor(std::min(Panel::kDialogWidth * scale, viewport->WorkSize.x - 48.0f * scale));
        ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0.0f), ImVec2(width, FLT_MAX));
        if (!ImGui::BeginPopupModal(id, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse))
        {
            return false;
        }
        if (ImGui::IsWindowAppearing())
        {
            // A mouse click hides the focus outline, and Enter and Space do nothing while it is hidden.
            ImGui::SetNavCursorVisible(true);
        }
        return true;
    }

    float DialogButtonWidth(const char* label, float scale)
    {
        return std::max(
            std::floor(Panel::kDialogButtonWidth * scale),
            std::floor(ImGui::CalcTextSize(label, nullptr, true).x + 24.0f * scale));
    }

    void AlignRight(float width)
    {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - width));
    }

    bool PrimaryButton(const char* label, const ImVec2& size)
    {
        const auto& p = Theme::GetOverseerPalette();
        ImGui::PushStyleColor(ImGuiCol_Button, p.accentFill);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, p.accentHover);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, p.accentFill);
        ImGui::PushStyleColor(ImGuiCol_Border, p.accentEdge);
        ImGui::PushStyleColor(ImGuiCol_Text, p.onAccent);
        const bool clicked = ImGui::Button(label, size);
        ImGui::PopStyleColor(5);
        return clicked;
    }

    float KeycapsWidth(const std::vector<std::string>& keys, float scale)
    {
        float width = 0.0f;
        for (const std::string& key : keys)
        {
            width += KeycapWidth(key, scale) + Panel::kKeyGap * scale;
        }
        return keys.empty() ? 0.0f : width - Panel::kKeyGap * scale;
    }

    void DrawKeycaps(ImDrawList* dl, const std::vector<std::string>& keys, ImVec2 pos, float scale, float alpha, ImU32 border)
    {
        const auto& p = Theme::GetOverseerPalette();
        const float height = Panel::kKeyHeight * scale;
        const float textY = pos.y + (height - ImGui::GetFontSize()) * 0.5f;
        for (const std::string& key : keys)
        {
            const bool modifier = key == "Ctrl" || key == "Alt" || key == "Shift" || key == "Win";
            const float width = KeycapWidth(key, scale);
            const ImVec2 end(pos.x + width, pos.y + height);
            dl->AddRectFilled(pos, end, Theme::ToU32(modifier ? p.bgPanel : p.bgRaised, alpha), 3.0f * scale);
            dl->AddRect(pos, end, border != 0 ? border : Theme::ToU32(modifier ? p.lineDim : p.fgMid, alpha), 3.0f * scale);
            const float textWidth = ImGui::CalcTextSize(key.c_str()).x;
            dl->AddText(ImVec2(pos.x + (width - textWidth) * 0.5f, textY), Theme::ToU32(modifier ? p.fgMid : p.fgHot, alpha), key.c_str());
            pos.x += width + Panel::kKeyGap * scale;
        }
    }
}
