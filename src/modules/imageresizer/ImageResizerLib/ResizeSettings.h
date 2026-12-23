#pragma once

#include "ResizeModels.h"

#include <string>
#include <string_view>

namespace imageresizer
{
    // Default path: %LOCALAPPDATA%\Microsoft\PowerToys\Image Resizer\settings.json
    std::wstring DefaultSettingsPath();

    // Loads ImageResizerSettings from JSON text. Never throws; missing/malformed fields fall back to defaults.
    ImageResizerSettings LoadSettingsFromJson(std::wstring_view jsonText);

    // Serializes ImageResizerSettings into PowerToys wrapped JSON, preserving any unknown keys in `existingJsonText`.
    std::wstring SaveSettingsToJson(const ImageResizerSettings& settings, std::wstring_view existingJsonText = L"");

    // Reads from disk (missing/corrupt file -> defaults).
    ImageResizerSettings LoadSettingsFromFile(const std::wstring& path = DefaultSettingsPath());

    // Atomic UTF-8 write preserving unknown keys from the existing file on disk.
    bool SaveSettingsToFile(const ImageResizerSettings& settings, const std::wstring& path = DefaultSettingsPath());
}
