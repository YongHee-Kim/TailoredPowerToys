#pragma once

#include <imgui.h>

#include <string>
#include <vector>

// Small drawing helpers shared by the views. Positions and widths are in pixels.
namespace SettingsGui::Views::Widgets
{
    std::string Ellipsize(const std::string& text, float maxWidth);

    float SwitchWidth(float scale) noexcept;
    float SwitchHeight(float scale) noexcept;
    void DrawSwitch(ImDrawList* dl, const ImVec2& pos, float scale, bool on, float alpha);

    // A switch with its label at the right. Click, Space or Enter flips `value`. Returns true when it changed.
    bool Switch(const char* label, bool* value, float scale);

    // The same setting as a row as wide as the content region: the label at the left, the switch at the right.
    bool SwitchRow(const char* label, bool* value, float scale);

    // A track that is filled up to the value. Show the value next to it. Returns true when it changed.
    bool Slider(const char* id, int* value, int low, int high, float width, float scale);

    // Explanation or secondary text, wrapped.
    void Hint(const char* text);

    // A lower button for the end of a row.
    bool SmallButton(const char* label);

    // A button that stays marked while `on`, for a choice in a toolbar. Returns true when it was clicked.
    bool ToggleButton(const char* label, bool on, const ImVec2& size = ImVec2(0.0f, 0.0f));

    // A short outlined label, such as the kind of an item. It stands on the text line.
    float TagWidth(const char* text, float scale);
    void Tag(const char* text, float scale);

    // A heading in the display font with a line under it, as wide as the content region.
    void SectionHeading(ImFont* displayFont, const char* text, float scale);

    // "label   value" with the values lined up at `labelWidth`.
    void DetailRow(const char* label, const std::string& value, float labelWidth);

    // A centred dialog of the standard width, or less in a narrow window. Its height follows the content. Call ImGui::EndPopup() when this returns true.
    bool BeginDialog(const char* id, float scale);
    float DialogButtonWidth(const char* label, float scale);
    // Moves the cursor so that `width` pixels end at the right edge.
    void AlignRight(float width);
    // The one yellow button of a dialog: it does what the dialog is about.
    bool PrimaryButton(const char* label, const ImVec2& size);

    // Keycaps, drawn the way the Shortcut Guide draws them. `border` marks a conflict, 0 for none.
    float KeycapsWidth(const std::vector<std::string>& keys, float scale);
    void DrawKeycaps(ImDrawList* dl, const std::vector<std::string>& keys, ImVec2 pos, float scale, float alpha, ImU32 border = 0);
}
