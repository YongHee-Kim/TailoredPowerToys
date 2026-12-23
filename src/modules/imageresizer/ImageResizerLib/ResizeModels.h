#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace imageresizer
{
    enum class ResizeFit : int
    {
        Fill = 0,
        Fit = 1,
        Stretch = 2
    };

    enum class ResizeUnit : int
    {
        Centimeter = 0,
        Inch = 1,
        Percent = 2,
        Pixel = 3
    };

    enum class PngInterlaceOption : int
    {
        Default = 0,
        On = 1,
        Off = 2
    };

    enum class TiffCompressOption : int
    {
        Default = 0,
        None = 1,
        Ccitt3 = 2,
        Ccitt4 = 3,
        Lzw = 4,
        Rle = 5,
        Zip = 6
    };

    struct ResizeSize
    {
        int id = 0;
        std::wstring name;
        ResizeFit fit = ResizeFit::Fit;
        double width = 0.0;
        double height = 0.0;
        ResizeUnit unit = ResizeUnit::Pixel;
        bool showHeight = true;

        bool operator==(const ResizeSize&) const = default;
    };

    // Upstream PowerToys Image Resizer default fallback encoder (JPEG).
    inline constexpr wchar_t kDefaultFallbackEncoderGuid[] = L"19e4a5aa-5662-4fc5-a0c0-1758028e1057";
    inline constexpr wchar_t kEncoderGuidPng[] = L"1b7cfaf4-713f-473c-bbcd-6137425faeaf";
    inline constexpr wchar_t kEncoderGuidJpeg[] = L"19e4a5aa-5662-4fc5-a0c0-1758028e1057";
    inline constexpr wchar_t kEncoderGuidBmp[] = L"0af1d87e-fcfe-4188-bdeb-a7906471cbe3";
    inline constexpr wchar_t kEncoderGuidGif[] = L"1f8a5601-7d4d-4cbd-9c82-1bc8d4eeb9a5";
    inline constexpr wchar_t kEncoderGuidTiff[] = L"163bcc30-e2e9-4f0b-961d-a3e9fdb788a3";
    inline constexpr wchar_t kEncoderGuidWmp[] = L"57a37caa-367a-4540-916b-f183c5093a4b";

    struct ImageResizerSettings
    {
        int selectedSizeIndex = 0; // 0..sizes.size()-1, or sizes.size() == Custom
        bool shrinkOnly = false;
        bool replace = false;
        bool ignoreOrientation = true;
        bool removeMetadata = false;
        int jpegQualityLevel = 90;
        PngInterlaceOption pngInterlaceOption = PngInterlaceOption::Default;
        TiffCompressOption tiffCompressOption = TiffCompressOption::Default;
        std::wstring fileNameFormat = L"%1 (%2)";
        bool keepDateModified = false;
        std::wstring fallbackEncoder = kDefaultFallbackEncoderGuid;
        std::vector<ResizeSize> sizes;
        ResizeSize customSize;

        static ImageResizerSettings Defaults();
        const ResizeSize& ActiveSize() const noexcept;
        std::wstring ResolveDisplayName(const ResizeSize& size) const;
    };

    inline std::wstring ResolvePresetDisplayName(std::wstring_view rawName)
    {
        if (rawName == L"$small$")
            return L"Small";
        if (rawName == L"$medium$")
            return L"Medium";
        if (rawName == L"$large$")
            return L"Large";
        if (rawName == L"$phone$")
            return L"Phone";
        return std::wstring(rawName);
    }

    inline ImageResizerSettings ImageResizerSettings::Defaults()
    {
        ImageResizerSettings s;
        s.sizes = {
            { 0, L"$small$", ResizeFit::Fit, 854.0, 480.0, ResizeUnit::Pixel, true },
            { 1, L"$medium$", ResizeFit::Fit, 1366.0, 768.0, ResizeUnit::Pixel, true },
            { 2, L"$large$", ResizeFit::Fit, 1920.0, 1080.0, ResizeUnit::Pixel, true },
            { 3, L"$phone$", ResizeFit::Fit, 320.0, 568.0, ResizeUnit::Pixel, true }
        };
        s.customSize = { -1, L"Custom", ResizeFit::Fit, 1024.0, 640.0, ResizeUnit::Pixel, true };
        return s;
    }

    inline const ResizeSize& ImageResizerSettings::ActiveSize() const noexcept
    {
        if (selectedSizeIndex >= 0 && static_cast<size_t>(selectedSizeIndex) < sizes.size())
        {
            return sizes[static_cast<size_t>(selectedSizeIndex)];
        }
        return customSize;
    }

    inline std::wstring ImageResizerSettings::ResolveDisplayName(const ResizeSize& size) const
    {
        return ResolvePresetDisplayName(size.name);
    }
}
