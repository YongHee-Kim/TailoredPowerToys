#pragma once

#include "AppState.h"

namespace SettingsGui::Views
{
    void RenderMenuBar(AppState& state);
    void RenderShortcutLedger(AppState& state, float panelWidth);
    void RenderStatusGrid(AppState& state);
    void RenderAboutModal(AppState& state);
    void RenderUpdateModal(AppState& state);
    void RenderToastOverlay(AppState& state);
    void RenderBootSplashOverlay(AppState& state);
}
