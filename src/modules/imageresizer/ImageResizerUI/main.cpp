#include "pch.h"
#include "resource.h"

#include <ResizeMath.h>
#include <ResizeModels.h>
#include <ResizeSettings.h>
#include <WicResizeEngine.h>

#include <common/logger/logger.h>
#include <common/utils/logger_helper.h>
#include <common/utils/process_path.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace
{
    constexpr wchar_t kWindowClass[] = L"PowerToys_ImGui_ImageResizer";
    constexpr wchar_t kWindowTitle[] = L"Image Resizer";
    constexpr wchar_t kRunnerExeName[] = L"PowerToys.exe";
    constexpr UINT WM_APP_PROGRESS = WM_APP + 1;
    constexpr UINT WM_APP_DONE = WM_APP + 2;
    constexpr int kBaseWidth = 520;
    constexpr int kBaseHeight = 520;
    constexpr float kBaseFontSize = 15.0f;

    constexpr const char* kFitLabels[] = { "Fill", "Fit", "Stretch" };
    constexpr const char* kUnitLabels[] = { "Centimeters", "Inches", "Percent", "Pixels" };
    constexpr const char* kInterlaceLabels[] = { "Default", "On", "Off" };
    constexpr const char* kTiffLabels[] = { "Default", "None", "CCITT3", "CCITT4", "LZW", "RLE", "ZIP" };
    struct EncoderOption
    {
        const char* label;
        const wchar_t* guid;
    };
    constexpr std::array<EncoderOption, 6> kEncoderOptions = { {
        { "JPEG", imageresizer::kEncoderGuidJpeg },
        { "PNG", imageresizer::kEncoderGuidPng },
        { "BMP", imageresizer::kEncoderGuidBmp },
        { "GIF", imageresizer::kEncoderGuidGif },
        { "TIFF", imageresizer::kEncoderGuidTiff },
        { "JPEG XR (WMP)", imageresizer::kEncoderGuidWmp }
    } };

    std::string WideToUtf8(std::wstring_view w)
    {
        if (w.empty()) return {};
        const int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
        if (len <= 0) return {};
        std::string out(static_cast<size_t>(len), '\0');
        WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), len, nullptr, nullptr);
        return out;
    }

    std::wstring Utf8ToWide(std::string_view s)
    {
        if (s.empty()) return {};
        const int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
        if (len <= 0) return {};
        std::wstring out(static_cast<size_t>(len), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
        return out;
    }

    void CopyToBuf(char* buf, size_t bufSize, const std::string& s)
    {
        if (bufSize == 0) return;
        const size_t n = std::min(s.size(), bufSize - 1);
        std::memcpy(buf, s.data(), n);
        buf[n] = '\0';
    }

    std::vector<std::wstring> ParsePathsFromBytes(const std::string& rawBytes)
    {
        std::vector<std::wstring> paths;
        if (rawBytes.empty())
        {
            return paths;
        }
        std::wstring text;
        if (rawBytes.size() % 2 == 0)
        {
            const size_t count = rawBytes.size() / 2;
            const auto* words = reinterpret_cast<const wchar_t*>(rawBytes.data());
            size_t nulCount = 0;
            for (size_t i = 0; i < count; ++i)
            {
                if (words[i] == L'\0') ++nulCount;
            }
            if (nulCount > 0 || (rawBytes.size() >= 4 && rawBytes[1] == '\0'))
            {
                text.assign(words, count);
            }
        }
        if (text.empty())
        {
            text = Utf8ToWide(rawBytes);
        }

        size_t start = 0;
        while (start < text.size())
        {
            size_t end = text.find_first_of(L"\r\n", start);
            if (end == std::wstring::npos) end = text.size();
            std::wstring_view line(text.data() + start, end - start);
            while (!line.empty() && (line.front() == L' ' || line.front() == L'\t' || line.front() == L'\xFEFF' || line.front() == L'\0'))
                line.remove_prefix(1);
            while (!line.empty() && (line.back() == L' ' || line.back() == L'\t' || line.back() == L'\0'))
                line.remove_suffix(1);
            if (!line.empty())
            {
                paths.emplace_back(line);
            }
            start = end + 1;
        }
        return paths;
    }

    std::string ReadAllFromHandle(HANDLE handle)
    {
        std::string bytes;
        char chunk[4096];
        for (;;)
        {
            DWORD read = 0;
            if (!ReadFile(handle, chunk, sizeof(chunk), &read, nullptr) || read == 0)
            {
                break;
            }
            bytes.append(chunk, read);
            if (bytes.size() > 16 * 1024 * 1024)
            {
                break;
            }
        }
        return bytes;
    }

    struct LaunchArgs
    {
        std::vector<std::wstring> files;
        std::wstring destinationDir;
        std::wstring pipeName;
    };

    LaunchArgs ParseLaunchArgs()
    {
        LaunchArgs out;
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        if (argv != nullptr)
        {
            for (int i = 1; i < argc; ++i)
            {
                const std::wstring_view arg(argv[i]);
                if ((arg == L"/d" || arg == L"--destination") && i + 1 < argc)
                {
                    out.destinationDir = argv[++i];
                }
                else if (arg.starts_with(L"\\\\.\\pipe\\"))
                {
                    out.pipeName = std::wstring(arg);
                }
                else if (!arg.empty())
                {
                    out.files.emplace_back(arg);
                }
            }
            LocalFree(argv);
        }

        if (!out.pipeName.empty())
        {
            const ULONGLONG deadline = GetTickCount64() + 5000;
            while (GetTickCount64() < deadline)
            {
                HANDLE pipe = CreateFileW(out.pipeName.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
                if (pipe != INVALID_HANDLE_VALUE)
                {
                    const std::string data = ReadAllFromHandle(pipe);
                    CloseHandle(pipe);
                    auto fromPipe = ParsePathsFromBytes(data);
                    out.files.insert(out.files.end(), fromPipe.begin(), fromPipe.end());
                    break;
                }
                if (GetLastError() == ERROR_PIPE_BUSY)
                {
                    WaitNamedPipeW(out.pipeName.c_str(), 100);
                }
                else
                {
                    Sleep(25);
                }
            }
        }
        else
        {
            HANDLE hStdIn = GetStdHandle(STD_INPUT_HANDLE);
            if (hStdIn != nullptr && hStdIn != INVALID_HANDLE_VALUE && GetFileType(hStdIn) == FILE_TYPE_PIPE)
            {
                const std::string data = ReadAllFromHandle(hStdIn);
                auto fromStdin = ParsePathsFromBytes(data);
                out.files.insert(out.files.end(), fromStdin.begin(), fromStdin.end());
            }
        }
        return out;
    }

    wil::unique_handle OpenSiblingRunnerProcess(const std::wstring& exeDir)
    {
        const std::filesystem::path expected = std::filesystem::path(exeDir) / kRunnerExeName;
        wil::unique_handle snap(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
        if (!snap || snap.get() == INVALID_HANDLE_VALUE)
        {
            snap.release();
            return {};
        }
        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof(pe);
        for (BOOL ok = Process32FirstW(snap.get(), &pe); ok; ok = Process32NextW(snap.get(), &pe))
        {
            if (_wcsicmp(pe.szExeFile, kRunnerExeName) != 0) continue;
            wil::unique_handle proc(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID));
            if (!proc) continue;
            std::wstring img(MAX_PATH * 2, L'\0');
            DWORD sz = static_cast<DWORD>(img.size());
            if (QueryFullProcessImageNameW(proc.get(), 0, img.data(), &sz))
            {
                img.resize(sz);
                std::error_code ec;
                if (std::filesystem::equivalent(img, expected, ec))
                {
                    return proc;
                }
            }
        }
        return {};
    }

    enum class ViewMode
    {
        Input,
        Progress,
        Results
    };

    struct AppState
    {
        HWND hwnd = nullptr;
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
        Microsoft::WRL::ComPtr<IDXGISwapChain> swapChain;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rtv;
        UINT pendingWidth = 0;
        UINT pendingHeight = 0;
        float dpiScale = 1.0f;
        bool needStyleRescale = true;
        int activeFrames = 4;

        std::vector<std::wstring> inputFiles;
        std::wstring destinationDir;
        imageresizer::ImageResizerSettings settings;
        std::wstring settingsPath;

        std::array<char, 256> fileNameBuf{};
        std::array<char, 64> newPresetNameBuf{};

        ViewMode mode = ViewMode::Input;
        std::atomic<bool> cancelFlag{ false };
        std::mutex progressLock;
        size_t completedCount = 0;
        size_t totalCount = 0;
        std::string currentFileUtf8;
        std::vector<imageresizer::ResizeFileResult> results;
        std::vector<imageresizer::ResizeFileResult> errors;
        std::thread worker;
        wil::unique_handle runnerProcess;

        void RequestFrames(int n = 3)
        {
            if (n > activeFrames) activeFrames = n;
        }
    };

    void CreateRenderTarget(AppState& st)
    {
        st.rtv.Reset();
        Microsoft::WRL::ComPtr<ID3D11Texture2D> back;
        if (SUCCEEDED(st.swapChain->GetBuffer(0, IID_PPV_ARGS(&back))))
        {
            st.device->CreateRenderTargetView(back.Get(), nullptr, &st.rtv);
        }
    }

    bool InitD3D(AppState& st)
    {
        DXGI_SWAP_CHAIN_DESC sd{};
        sd.BufferCount = 2;
        sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.BufferDesc.RefreshRate.Numerator = 60;
        sd.BufferDesc.RefreshRate.Denominator = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.OutputWindow = st.hwnd;
        sd.SampleDesc.Count = 1;
        sd.Windowed = TRUE;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

        const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
        D3D_FEATURE_LEVEL created{};
        HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, ARRAYSIZE(levels), D3D11_SDK_VERSION, &sd, &st.swapChain, &st.device, &created, &st.context);
        if (FAILED(hr))
        {
            hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, ARRAYSIZE(levels), D3D11_SDK_VERSION, &sd, &st.swapChain, &st.device, &created, &st.context);
        }
        if (FAILED(hr))
        {
            return false;
        }
        CreateRenderTarget(st);
        return st.rtv != nullptr;
    }

    void ApplyStyle(AppState& st)
    {
        ImGuiStyle style;
        ImGui::StyleColorsDark(&style);
        style.WindowRounding = 0.0f;
        style.FrameRounding = 4.0f;
        style.GrabRounding = 4.0f;
        style.WindowPadding = ImVec2(16.0f, 14.0f);
        style.FramePadding = ImVec2(8.0f, 5.0f);
        style.ItemSpacing = ImVec2(8.0f, 8.0f);
        style.ScaleAllSizes(st.dpiScale);
        style.FontScaleDpi = st.dpiScale;
        style.Colors[ImGuiCol_WindowBg] = ImVec4(0.08f, 0.09f, 0.11f, 1.0f);
        style.Colors[ImGuiCol_FrameBg] = ImVec4(0.14f, 0.16f, 0.19f, 1.0f);
        style.Colors[ImGuiCol_Button] = ImVec4(0.18f, 0.22f, 0.27f, 1.0f);
        style.Colors[ImGuiCol_ButtonHovered] = ImVec4(0.24f, 0.30f, 0.38f, 1.0f);
        style.Colors[ImGuiCol_Header] = ImVec4(0.18f, 0.25f, 0.35f, 1.0f);
        ImGui::GetStyle() = style;
        st.needStyleRescale = false;
    }

    std::string FormatSizeSummary(const imageresizer::ResizeSize& sz)
    {
        const std::string name = WideToUtf8(imageresizer::ResolvePresetDisplayName(sz.name));
        const char* fit = kFitLabels[std::clamp(static_cast<int>(sz.fit), 0, 2)];
        const char* unit = kUnitLabels[std::clamp(static_cast<int>(sz.unit), 0, 3)];
        if (sz.unit == imageresizer::ResizeUnit::Percent)
        {
            return std::format("{} ({} {:.0f}% x {:.0f}%)", name, fit, sz.width, sz.height);
        }
        return std::format("{} ({} {:.0f} x {:.0f} {})", name, fit, sz.width, sz.height, unit);
    }

    void StartResize(AppState& st)
    {
        if (st.inputFiles.empty() || st.worker.joinable())
        {
            return;
        }
        st.settings.fileNameFormat = Utf8ToWide(st.fileNameBuf.data());
        if (st.settings.fileNameFormat.empty())
        {
            st.settings.fileNameFormat = L"%1 (%2)";
        }
        imageresizer::SaveSettingsToFile(st.settings, st.settingsPath);

        st.cancelFlag.store(false);
        {
            std::scoped_lock lock(st.progressLock);
            st.completedCount = 0;
            st.totalCount = st.inputFiles.size();
            st.currentFileUtf8.clear();
            st.results.clear();
            st.errors.clear();
        }
        st.mode = ViewMode::Progress;
        st.RequestFrames(4);

        const HWND hwnd = st.hwnd;
        const auto files = st.inputFiles;
        const auto destDir = st.destinationDir;
        const auto settings = st.settings;

        st.worker = std::thread([&st, hwnd, files, destDir, settings]() {
            const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            auto results = imageresizer::ResizeImageBatch(
                files,
                destDir,
                settings,
                st.cancelFlag,
                [&st, hwnd](size_t completed, size_t total, const std::wstring& curPath) {
                    {
                        std::scoped_lock lock(st.progressLock);
                        st.completedCount = completed;
                        st.totalCount = total;
                        st.currentFileUtf8 = WideToUtf8(std::filesystem::path(curPath).filename().wstring());
                    }
                    PostMessageW(hwnd, WM_APP_PROGRESS, 0, 0);
                });
            if (SUCCEEDED(coHr))
            {
                CoUninitialize();
            }
            {
                std::scoped_lock lock(st.progressLock);
                st.results = std::move(results);
                st.errors.clear();
                for (const auto& r : st.results)
                {
                    if (!r.succeeded)
                    {
                        st.errors.push_back(r);
                    }
                }
            }
            PostMessageW(hwnd, WM_APP_DONE, 0, 0);
        });
    }

    void RenderInputView(AppState& st)
    {
        const size_t n = st.inputFiles.size();
        ImGui::TextColored(ImVec4(0.42f, 0.78f, 1.0f, 1.0f), n == 1 ? "Resize 1 picture" : "Resize %zu pictures", n);
        if (!st.destinationDir.empty())
        {
            ImGui::TextDisabled("Destination: %s", WideToUtf8(st.destinationDir).c_str());
        }
        if (n == 0)
        {
            ImGui::Spacing();
            ImGui::TextWrapped("No input files were provided. Launch Image Resizer from File Explorer's context menu or pass image paths on the command line.");
        }

        ImGui::Separator();
        ImGui::Spacing();

        const int customIdx = static_cast<int>(st.settings.sizes.size());
        const bool isCustom = (st.settings.selectedSizeIndex >= customIdx);
        const std::string preview = isCustom ? FormatSizeSummary(st.settings.customSize) : FormatSizeSummary(st.settings.sizes[static_cast<size_t>(st.settings.selectedSizeIndex)]);

        ImGui::TextUnformatted("Select a size:");
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::BeginCombo("##preset", preview.c_str()))
        {
            for (size_t i = 0; i < st.settings.sizes.size(); ++i)
            {
                const bool selected = (st.settings.selectedSizeIndex == static_cast<int>(i));
                const std::string label = FormatSizeSummary(st.settings.sizes[i]) + "##" + std::to_string(i);
                if (ImGui::Selectable(label.c_str(), selected))
                {
                    st.settings.selectedSizeIndex = static_cast<int>(i);
                }
            }
            const bool customSelected = (st.settings.selectedSizeIndex == customIdx);
            if (ImGui::Selectable("Custom##custom", customSelected))
            {
                st.settings.selectedSizeIndex = customIdx;
            }
            ImGui::EndCombo();
        }

        if (isCustom)
        {
            ImGui::Spacing();
            int fit = static_cast<int>(st.settings.customSize.fit);
            int unit = static_cast<int>(st.settings.customSize.unit);
            ImGui::SetNextItemWidth(110.0f * st.dpiScale);
            if (ImGui::Combo("##fit", &fit, kFitLabels, ARRAYSIZE(kFitLabels)))
            {
                st.settings.customSize.fit = static_cast<imageresizer::ResizeFit>(fit);
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(90.0f * st.dpiScale);
            double w = st.settings.customSize.width;
            if (ImGui::InputDouble("##cw", &w, 0.0, 0.0, "%.0f"))
            {
                st.settings.customSize.width = std::max(0.0, w);
            }
            ImGui::SameLine();
            ImGui::TextUnformatted("x");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(90.0f * st.dpiScale);
            double h = st.settings.customSize.height;
            if (ImGui::InputDouble("##ch", &h, 0.0, 0.0, "%.0f"))
            {
                st.settings.customSize.height = std::max(0.0, h);
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::Combo("##unit", &unit, kUnitLabels, ARRAYSIZE(kUnitLabels)))
            {
                st.settings.customSize.unit = static_cast<imageresizer::ResizeUnit>(unit);
            }
            ImGui::TextDisabled("Enter 0 for width or height to calculate automatically.");
        }

        ImGui::Spacing();
        ImGui::Checkbox("Make pictures smaller but not larger", &st.settings.shrinkOnly);
        ImGui::Checkbox("Ignore the orientation of pictures", &st.settings.ignoreOrientation);
        ImGui::Checkbox("Resize the original pictures (don't create copies)", &st.settings.replace);
        ImGui::Checkbox("Remove metadata that doesn't affect rendering", &st.settings.removeMetadata);
        ImGui::Checkbox("Keep date modified", &st.settings.keepDateModified);

        ImGui::Spacing();
        if (ImGui::CollapsingHeader("Encoding & filename options"))
        {
            ImGui::SliderInt("JPEG quality", &st.settings.jpegQualityLevel, 1, 100);
            int interlace = static_cast<int>(st.settings.pngInterlaceOption);
            if (ImGui::Combo("PNG interlacing", &interlace, kInterlaceLabels, ARRAYSIZE(kInterlaceLabels)))
            {
                st.settings.pngInterlaceOption = static_cast<imageresizer::PngInterlaceOption>(interlace);
            }
            int tiff = static_cast<int>(st.settings.tiffCompressOption);
            if (ImGui::Combo("TIFF compression", &tiff, kTiffLabels, ARRAYSIZE(kTiffLabels)))
            {
                st.settings.tiffCompressOption = static_cast<imageresizer::TiffCompressOption>(tiff);
            }
            int encIdx = 0;
            for (size_t i = 0; i < kEncoderOptions.size(); ++i)
            {
                if (_wcsicmp(st.settings.fallbackEncoder.c_str(), kEncoderOptions[i].guid) == 0)
                {
                    encIdx = static_cast<int>(i);
                    break;
                }
            }
            if (ImGui::BeginCombo("Fallback encoder", kEncoderOptions[encIdx].label))
            {
                for (size_t i = 0; i < kEncoderOptions.size(); ++i)
                {
                    if (ImGui::Selectable(kEncoderOptions[i].label, static_cast<int>(i) == encIdx))
                    {
                        st.settings.fallbackEncoder = kEncoderOptions[i].guid;
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::InputText("Filename format", st.fileNameBuf.data(), st.fileNameBuf.size());
            ImGui::TextDisabled("%1=name  %2=size  %3/%4=selected W/H  %5/%6=actual W/H");

            ImGui::Separator();
            ImGui::TextUnformatted("Saved presets:");
            int removeIdx = -1;
            for (size_t i = 0; i < st.settings.sizes.size(); ++i)
            {
                ImGui::PushID(static_cast<int>(i));
                ImGui::TextUnformatted(FormatSizeSummary(st.settings.sizes[i]).c_str());
                if (st.settings.sizes.size() > 1)
                {
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Delete"))
                    {
                        removeIdx = static_cast<int>(i);
                    }
                }
                ImGui::PopID();
            }
            if (removeIdx >= 0)
            {
                st.settings.sizes.erase(st.settings.sizes.begin() + removeIdx);
                if (st.settings.selectedSizeIndex >= static_cast<int>(st.settings.sizes.size()))
                {
                    st.settings.selectedSizeIndex = 0;
                }
            }
            ImGui::InputTextWithHint("##newpreset", "New preset name", st.newPresetNameBuf.data(), st.newPresetNameBuf.size());
            ImGui::SameLine();
            if (ImGui::Button("Add from Custom"))
            {
                std::wstring name = Utf8ToWide(st.newPresetNameBuf.data());
                if (!name.empty())
                {
                    imageresizer::ResizeSize copy = st.settings.customSize;
                    copy.id = static_cast<int>(st.settings.sizes.size());
                    copy.name = std::move(name);
                    st.settings.sizes.push_back(std::move(copy));
                    st.newPresetNameBuf.fill('\0');
                }
            }
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        const float btnW = 110.0f * st.dpiScale;
        const float avail = ImGui::GetContentRegionAvail().x;
        ImGui::SetCursorPosX(std::max(0.0f, avail - btnW * 2.0f - ImGui::GetStyle().ItemSpacing.x + ImGui::GetCursorPosX()));

        ImGui::BeginDisabled(n == 0);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.11f, 0.45f, 0.78f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.16f, 0.54f, 0.90f, 1.0f));
        if (ImGui::Button("Resize", ImVec2(btnW, 0.0f)))
        {
            StartResize(st);
        }
        ImGui::PopStyleColor(2);
        ImGui::EndDisabled();

        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(btnW, 0.0f)))
        {
            PostMessageW(st.hwnd, WM_CLOSE, 0, 0);
        }

        if (n > 0 && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Enter))
        {
            StartResize(st);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Escape))
        {
            PostMessageW(st.hwnd, WM_CLOSE, 0, 0);
        }
    }

    void RenderProgressView(AppState& st)
    {
        size_t done = 0;
        size_t total = 1;
        std::string curFile;
        {
            std::scoped_lock lock(st.progressLock);
            done = st.completedCount;
            total = std::max<size_t>(1, st.totalCount);
            curFile = st.currentFileUtf8;
        }
        const float frac = static_cast<float>(done) / static_cast<float>(total);
        ImGui::TextColored(ImVec4(0.42f, 0.78f, 1.0f, 1.0f), "Resizing pictures... (%zu / %zu)", done, total);
        ImGui::Spacing();
        ImGui::ProgressBar(frac, ImVec2(-1.0f, 22.0f * st.dpiScale));
        if (!curFile.empty())
        {
            ImGui::TextDisabled("%s", curFile.c_str());
        }
        ImGui::Spacing();
        if (ImGui::Button("Cancel", ImVec2(110.0f * st.dpiScale, 0.0f)))
        {
            st.cancelFlag.store(true);
        }
    }

    void RenderResultsView(AppState& st)
    {
        std::vector<imageresizer::ResizeFileResult> errors;
        size_t total = 0;
        {
            std::scoped_lock lock(st.progressLock);
            errors = st.errors;
            total = st.results.size();
        }
        ImGui::TextColored(ImVec4(1.0f, 0.50f, 0.40f, 1.0f), "Completed %zu of %zu with %zu error(s)", total - errors.size(), total, errors.size());
        ImGui::Separator();
        ImGui::BeginChild("##errors", ImVec2(0.0f, -44.0f * st.dpiScale), ImGuiChildFlags_Borders);
        for (const auto& err : errors)
        {
            ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.45f, 1.0f), "%s", WideToUtf8(std::filesystem::path(err.inputPath).filename().wstring()).c_str());
            ImGui::TextWrapped("  %s", WideToUtf8(err.errorMessage).c_str());
        }
        ImGui::EndChild();
        if (ImGui::Button("Close", ImVec2(110.0f * st.dpiScale, 0.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape))
        {
            PostMessageW(st.hwnd, WM_CLOSE, 0, 0);
        }
    }

    LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam))
        {
            return 1;
        }
        auto* st = reinterpret_cast<AppState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE)
        {
            const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }
        if (st == nullptr)
        {
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        switch (msg)
        {
        case WM_SIZE:
            if (wParam != SIZE_MINIMIZED)
            {
                st->pendingWidth = LOWORD(lParam);
                st->pendingHeight = HIWORD(lParam);
                st->RequestFrames(3);
            }
            return 0;
        case WM_DPICHANGED:
            st->dpiScale = static_cast<float>(HIWORD(wParam)) / 96.0f;
            st->needStyleRescale = true;
            if (const auto* suggested = reinterpret_cast<const RECT*>(lParam))
            {
                SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, suggested->right - suggested->left, suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
            }
            st->RequestFrames(3);
            return 0;
        case WM_APP_PROGRESS:
            st->RequestFrames(2);
            return 0;
        case WM_APP_DONE:
            if (st->worker.joinable())
            {
                st->worker.join();
            }
            {
                std::scoped_lock lock(st->progressLock);
                if (st->errors.empty())
                {
                    PostMessageW(hwnd, WM_CLOSE, 0, 0);
                    return 0;
                }
            }
            st->mode = ViewMode::Results;
            st->RequestFrames(3);
            return 0;
        case WM_CLOSE:
            st->cancelFlag.store(true);
            if (st->worker.joinable())
            {
                st->worker.join();
            }
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            if (msg == WM_MOUSEMOVE || msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP || msg == WM_MOUSEWHEEL || msg == WM_KEYDOWN || msg == WM_KEYUP || msg == WM_CHAR)
            {
                st->RequestFrames(2);
            }
            break;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

int WINAPI wWinMain(_In_ HINSTANCE hInstance, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    LoggerHelpers::init_logger(L"Image Resizer", L"UI", LogSettings::imageResizerLoggerName);

    LaunchArgs args = ParseLaunchArgs();
    AppState st;
    st.inputFiles = std::move(args.files);
    st.destinationDir = std::move(args.destinationDir);
    st.settingsPath = imageresizer::DefaultSettingsPath();
    st.settings = imageresizer::LoadSettingsFromFile(st.settingsPath);
    CopyToBuf(st.fileNameBuf.data(), st.fileNameBuf.size(), WideToUtf8(st.settings.fileNameFormat));
    st.runnerProcess = OpenSiblingRunnerProcess(get_module_folderpath());

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_CLASSDC;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hIcon = static_cast<HICON>(LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_IMAGERESIZER), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kWindowClass;
    RegisterClassExW(&wc);

    const UINT dpi = GetDpiForSystem();
    st.dpiScale = static_cast<float>(dpi) / 96.0f;
    const int winW = static_cast<int>(kBaseWidth * st.dpiScale);
    const int winH = static_cast<int>(kBaseHeight * st.dpiScale);
    const int sx = (GetSystemMetrics(SM_CXSCREEN) - winW) / 2;
    const int sy = (GetSystemMetrics(SM_CYSCREEN) - winH) / 2;

    st.hwnd = CreateWindowExW(
        0,
        kWindowClass,
        kWindowTitle,
        WS_OVERLAPPEDWINDOW,
        sx,
        sy,
        winW,
        winH,
        nullptr,
        nullptr,
        hInstance,
        &st);

    if (st.hwnd != nullptr)
    {
        BOOL dark = TRUE;
        DwmSetWindowAttribute(st.hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));

        if (InitD3D(st))
        {
            IMGUI_CHECKVERSION();
            ImGui::CreateContext();
            ImGuiIO& io = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.Fonts->AddFontDefaultVector();
            // Load Segoe UI when available for crisp UI text.
            const std::wstring segoePath = L"C:\\Windows\\Fonts\\segoeui.ttf";
            if (GetFileAttributesW(segoePath.c_str()) != INVALID_FILE_ATTRIBUTES)
            {
                io.Fonts->Clear();
                io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf", kBaseFontSize);
            }

            ImGui_ImplWin32_Init(st.hwnd);
            ImGui_ImplDX11_Init(st.device.Get(), st.context.Get());
            ShowWindow(st.hwnd, SW_SHOW);
            UpdateWindow(st.hwnd);

            bool done = false;
            while (!done)
            {
                MSG msg{};
                while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
                {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                    if (msg.message == WM_QUIT)
                    {
                        done = true;
                    }
                }
                if (done) break;

                if (st.activeFrames <= 0 && st.mode != ViewMode::Progress)
                {
                    HANDLE runnerH = st.runnerProcess.get();
                    const DWORD count = runnerH != nullptr ? 1U : 0U;
                    const DWORD res = MsgWaitForMultipleObjects(count, &runnerH, FALSE, INFINITE, QS_ALLINPUT);
                    if (count == 1 && res == WAIT_OBJECT_0)
                    {
                        PostMessageW(st.hwnd, WM_CLOSE, 0, 0);
                        continue;
                    }
                    st.RequestFrames(2);
                    continue;
                }

                if (st.pendingWidth != 0 && st.pendingHeight != 0)
                {
                    st.rtv.Reset();
                    st.swapChain->ResizeBuffers(0, st.pendingWidth, st.pendingHeight, DXGI_FORMAT_UNKNOWN, 0);
                    st.pendingWidth = 0;
                    st.pendingHeight = 0;
                    CreateRenderTarget(st);
                }
                if (st.needStyleRescale)
                {
                    ApplyStyle(st);
                }

                ImGui_ImplDX11_NewFrame();
                ImGui_ImplWin32_NewFrame();
                ImGui::NewFrame();

                const ImGuiViewport* vp = ImGui::GetMainViewport();
                ImGui::SetNextWindowPos(vp->WorkPos);
                ImGui::SetNextWindowSize(vp->WorkSize);
                ImGui::Begin("##main", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);

                switch (st.mode)
                {
                case ViewMode::Input: RenderInputView(st); break;
                case ViewMode::Progress: RenderProgressView(st); break;
                case ViewMode::Results: RenderResultsView(st); break;
                }

                ImGui::End();
                ImGui::Render();

                constexpr float clearColor[4] = { 0.08f, 0.09f, 0.11f, 1.0f };
                ID3D11RenderTargetView* rtv = st.rtv.Get();
                st.context->OMSetRenderTargets(1, &rtv, nullptr);
                st.context->ClearRenderTargetView(rtv, clearColor);
                ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
                st.swapChain->Present(1, 0);

                if (st.activeFrames > 0)
                {
                    --st.activeFrames;
                }
            }

            ImGui_ImplDX11_Shutdown();
            ImGui_ImplWin32_Shutdown();
            ImGui::DestroyContext();
        }
    }

    if (st.worker.joinable())
    {
        st.cancelFlag.store(true);
        st.worker.join();
    }
    UnregisterClassW(kWindowClass, hInstance);
    if (SUCCEEDED(coHr))
    {
        CoUninitialize();
    }
    return 0;
}
