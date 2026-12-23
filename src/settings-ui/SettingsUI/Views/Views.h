#pragma once

#include "AppState.h"

namespace SettingsGui::Views
{
    // Panels take their position and size in pixels, inside the root window.
    void RenderHeader(AppState& state, const ImVec2& size);
    void RenderModuleList(AppState& state, const ImVec2& pos, const ImVec2& size);
    void RenderShortcutPanel(AppState& state, const ImVec2& pos, const ImVec2& size);
    void RenderFooter(AppState& state, const ImVec2& pos, const ImVec2& size);

    void RenderAboutModal(AppState& state);
    void RenderResetKeymapModal(AppState& state);
    void RenderUpdateModal(AppState& state);
    void RenderToastOverlay(AppState& state);
    void RenderBootSplashOverlay(AppState& state);
}
