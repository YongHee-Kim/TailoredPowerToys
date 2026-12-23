#include "pch.h"
#include "resource.h"

#include <ExplorerSelection.h>
#include <FileClassifier.h>
#include <FolderDriveScanner.h>
#include <ImageLoader.h>
#include <MediaEngineHost.h>
#include <PeekSettings.h>
#include <ShellPreviewHost.h>
#include <SqliteReader.h>
#include <TextCodeLoader.h>
#include <ZipArchiveReader.h>

#include <MarkdownPreviewHandler/MarkdownParser.h>
#include <PdfHandlers/PdfRenderEngine.h>
#include <SvgHandlers/SvgRenderEngine.h>

#include <common/interop/shared_constants.h>
#include <common/logger/logger.h>
#include <common/utils/logger_helper.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace
{
    constexpr wchar_t kWindowClass[] = L"PowerToys_ImGui_Peek";
    constexpr wchar_t kWindowTitle[] = L"Peek";
    constexpr UINT WM_APP_PREVIEW_READY = WM_APP + 1;
    constexpr UINT WM_APP_FOLDER_STATS = WM_APP + 2;
    constexpr float kBaseFontSize = 15.0f;

    std::string WideToUtf8(std::wstring_view w)
    {
        if (w.empty()) return {};
        const int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
        if (len <= 0) return {};
        std::string out(static_cast<size_t>(len), '\0');
        WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), len, nullptr, nullptr);
        return out;
    }

    std::string FormatBytes(uint64_t bytes)
    {
        constexpr const char* kUnits[] = { "B", "KB", "MB", "GB", "TB" };
        double val = static_cast<double>(bytes);
        size_t u = 0;
        while (val >= 1024.0 && u + 1 < std::size(kUnits))
        {
            val /= 1024.0;
            ++u;
        }
        if (u == 0) return std::format("{} B", bytes);
        return std::format("{:.2f} {}", val, kUnits[u]);
    }

    std::string FormatTime(double sec)
    {
        if (!std::isfinite(sec) || sec < 0.0) sec = 0.0;
        const int total = static_cast<int>(sec);
        const int m = total / 60;
        const int s = total % 60;
        return std::format("{:02d}:{:02d}", m, s);
    }

    std::string FormatFileTime(const std::filesystem::path& path)
    {
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad))
        {
            return {};
        }
        FILETIME localFt{};
        FileTimeToLocalFileTime(&fad.ftLastWriteTime, &localFt);
        SYSTEMTIME st{};
        FileTimeToSystemTime(&localFt, &st);
        return std::format("{:04d}-{:02d}-{:02d} {:02d}:{:02d}", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
    }

    void CopyTextToClipboard(HWND hwnd, const std::wstring& text)
    {
        if (!OpenClipboard(hwnd)) return;
        EmptyClipboard();
        const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
        HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (mem)
        {
            void* ptr = GlobalLock(mem);
            if (ptr)
            {
                std::memcpy(ptr, text.c_str(), bytes);
                GlobalUnlock(mem);
                SetClipboardData(CF_UNICODETEXT, mem);
            }
            else
            {
                GlobalFree(mem);
            }
        }
        CloseClipboard();
    }

    void BgraToRgbaInPlace(std::vector<uint8_t>& buf) noexcept
    {
        for (size_t i = 0; i + 3 < buf.size(); i += 4)
        {
            std::swap(buf[i], buf[i + 2]);
        }
    }

    struct GpuTexture
    {
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t delayMs = 100;
    };

    struct PreviewPayload
    {
        uint64_t generation = 0;
        std::filesystem::path path;
        peek::PeekKind kind = peek::PeekKind::Unsupported;
        std::wstring typeName;
        uint64_t fileSize = 0;
        std::string modifiedStr;
        bool ok = false;
        std::wstring error;

        peek::LoadedImage image;
        peek::TextDocument text;
        MarkdownDocument markdown;
        peek::ZipArchiveInfo zip;
        peek::SqliteDatabaseInfo sqlite;
        peek::DriveSummary drive;
        peek::ThumbnailRgba thumb;

        uint32_t pdfPageIndex = 0;
        uint32_t pdfPageCount = 0;
    };

    struct FolderStatsPayload
    {
        uint64_t generation = 0;
        peek::FolderStats stats;
    };

    struct AppState
    {
        HWND hwnd = nullptr;
        bool standaloneMode = false;
        bool isVisible = false;
        bool modalOpen = false;
        bool requestQuit = false;
        bool needsRender = true;
        float dpiScale = 1.0f;

        Microsoft::WRL::ComPtr<ID3D11Device> device;
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
        Microsoft::WRL::ComPtr<IDXGISwapChain> swapChain;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rtv;

        wil::unique_event_nothrow showEvent;
        wil::unique_event_nothrow terminateEvent;
        wil::unique_handle runnerProcess;

        peek::PeekSettings settings;
        std::filesystem::path settingsPath;

        std::vector<std::filesystem::path> items;
        size_t currentIndex = 0;

        std::atomic<uint64_t> generation{ 0 };
        std::mutex payloadMutex;
        std::unique_ptr<PreviewPayload> pendingPayload;
        std::unique_ptr<FolderStatsPayload> pendingFolderStats;
        std::jthread workerThread;
        std::jthread folderThread;

        // Active rendered state
        peek::PeekKind activeKind = peek::PeekKind::Unsupported;
        std::filesystem::path activePath;
        std::wstring activeTypeName;
        uint64_t activeFileSize = 0;
        std::string activeModified;
        std::wstring activeError;
        bool loading = false;
        bool previewReady = false;

        std::vector<GpuTexture> textures;
        size_t animFrameIndex = 0;
        std::chrono::steady_clock::time_point lastAnimTick = std::chrono::steady_clock::now();
        GpuTexture thumbTexture;

        peek::TextDocument textDoc;
        MarkdownDocument mdDoc;
        peek::ZipArchiveInfo zipInfo;
        peek::SqliteDatabaseInfo sqliteInfo;
        int selectedSqliteTable = 0;
        peek::DriveSummary driveInfo;
        peek::FolderStats folderStats;
        bool folderScanning = false;

        uint32_t pdfPageIndex = 0;
        uint32_t pdfPageCount = 0;
        float zoom = 1.0f;

        // Find in text/code
        bool showFindBar = false;
        bool focusFindInput = false;
        char findQuery[128]{};
        int findMatchLine = -1;
        bool pendingScrollToLine = false;

        // Native child hosts
        peek::MediaEngineHost mediaHost;
        peek::ShellPreviewHost shellHost;
        bool shellActive = false;
        bool mediaActive = false;
        RECT lastCanvasRect{};

        // Delete dialog state
        bool openDeletePopup = false;
    };

    void ReleaseRtv(AppState& app)
    {
        app.rtv.Reset();
    }

    void CreateRtv(AppState& app)
    {
        ReleaseRtv(app);
        if (!app.swapChain || !app.device) return;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> backBuffer;
        if (SUCCEEDED(app.swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer))) && backBuffer)
        {
            app.device->CreateRenderTargetView(backBuffer.Get(), nullptr, &app.rtv);
        }
    }

    bool InitD3D(AppState& app, HWND hwnd)
    {
        DXGI_SWAP_CHAIN_DESC sd{};
        sd.BufferCount = 2;
        sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.OutputWindow = hwnd;
        sd.SampleDesc.Count = 1;
        sd.Windowed = TRUE;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

        const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
        D3D_FEATURE_LEVEL chosen{};
        HRESULT hr = D3D11CreateDeviceAndSwapChain(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, ARRAYSIZE(levels),
            D3D11_SDK_VERSION, &sd, &app.swapChain, &app.device, &chosen, &app.context);
        if (FAILED(hr))
        {
            hr = D3D11CreateDeviceAndSwapChain(
                nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, ARRAYSIZE(levels),
                D3D11_SDK_VERSION, &sd, &app.swapChain, &app.device, &chosen, &app.context);
        }
        if (FAILED(hr)) return false;
        CreateRtv(app);
        return app.rtv != nullptr;
    }

    GpuTexture UploadTextureRgba(ID3D11Device* device, uint32_t w, uint32_t h, const uint8_t* pixels, uint32_t delayMs = 100)
    {
        GpuTexture tex;
        if (!device || w == 0 || h == 0 || !pixels) return tex;

        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = w;
        desc.Height = h;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

        D3D11_SUBRESOURCE_DATA init{};
        init.pSysMem = pixels;
        init.SysMemPitch = w * 4u;

        Microsoft::WRL::ComPtr<ID3D11Texture2D> gpuTex;
        if (FAILED(device->CreateTexture2D(&desc, &init, &gpuTex)) || !gpuTex) return tex;

        D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
        srvDesc.Format = desc.Format;
        srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        srvDesc.Texture2D.MipLevels = 1;
        if (FAILED(device->CreateShaderResourceView(gpuTex.Get(), &srvDesc, &tex.srv))) return tex;

        tex.width = w;
        tex.height = h;
        tex.delayMs = delayMs;
        return tex;
    }

    void ApplyImGuiTheme(float dpiScale)
    {
        ImGuiIO& io = ImGui::GetIO();
        io.Fonts->Clear();
        const float fontSize = std::round(kBaseFontSize * dpiScale);
        if (std::filesystem::exists(L"C:\\Windows\\Fonts\\segoeui.ttf"))
        {
            io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf", fontSize);
        }
        else
        {
            ImFontConfig cfg;
            cfg.SizePixels = fontSize;
            io.Fonts->AddFontDefault(&cfg);
        }
        io.Fonts->Build();
        ImGui_ImplDX11_InvalidateDeviceObjects();

        ImGui::StyleColorsDark();
        ImGuiStyle& s = ImGui::GetStyle();
        s.WindowRounding = 0.0f;
        s.FrameRounding = 5.0f;
        s.PopupRounding = 6.0f;
        s.ScrollbarRounding = 6.0f;
        s.FramePadding = ImVec2(8.0f * dpiScale, 5.0f * dpiScale);
        s.ItemSpacing = ImVec2(8.0f * dpiScale, 6.0f * dpiScale);
        s.Colors[ImGuiCol_WindowBg] = ImVec4(0.11f, 0.11f, 0.12f, 1.0f);
        s.Colors[ImGuiCol_ChildBg] = ImVec4(0.09f, 0.09f, 0.10f, 1.0f);
        s.Colors[ImGuiCol_Button] = ImVec4(0.20f, 0.21f, 0.24f, 1.0f);
        s.Colors[ImGuiCol_ButtonHovered] = ImVec4(0.28f, 0.30f, 0.35f, 1.0f);
        s.Colors[ImGuiCol_ButtonActive] = ImVec4(0.16f, 0.45f, 0.85f, 1.0f);
        s.Colors[ImGuiCol_Header] = ImVec4(0.18f, 0.36f, 0.65f, 0.85f);
        s.Colors[ImGuiCol_FrameBg] = ImVec4(0.16f, 0.17f, 0.19f, 1.0f);
        s.Colors[ImGuiCol_TableHeaderBg] = ImVec4(0.17f, 0.18f, 0.21f, 1.0f);
        s.Colors[ImGuiCol_TableRowBgAlt] = ImVec4(1.0f, 1.0f, 1.0f, 0.03f);
    }

    void ApplyWindowStyleFromSettings(AppState& app)
    {
        if (!app.hwnd) return;
        const HWND insertAfter = app.settings.alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST;
        SetWindowPos(app.hwnd, insertAfter, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

        LONG_PTR ex = GetWindowLongPtrW(app.hwnd, GWL_EXSTYLE);
        if (app.settings.showTaskbarIcon || app.standaloneMode)
        {
            ex = (ex | WS_EX_APPWINDOW) & ~WS_EX_TOOLWINDOW;
        }
        else
        {
            ex = (ex | WS_EX_TOOLWINDOW) & ~WS_EX_APPWINDOW;
        }
        SetWindowLongPtrW(app.hwnd, GWL_EXSTYLE, ex);
        SetWindowPos(app.hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED | SWP_NOACTIVATE);
    }

    void HideNativeHosts(AppState& app) noexcept
    {
        app.mediaHost.Show(false);
        app.shellHost.Show(false);
    }

    void StopAndClearPreview(AppState& app)
    {
        app.generation.fetch_add(1, std::memory_order_release);
        app.folderThread.request_stop();
        app.mediaHost.Close();
        app.shellHost.Unload();
        app.shellActive = false;
        app.mediaActive = false;
        app.textures.clear();
        app.thumbTexture = {};
        app.animFrameIndex = 0;
        app.textDoc = {};
        app.mdDoc = {};
        app.zipInfo = {};
        app.sqliteInfo = {};
        app.selectedSqliteTable = 0;
        app.driveInfo = {};
        app.folderStats = {};
        app.folderScanning = false;
        app.activeError.clear();
        app.findMatchLine = -1;
        app.loading = false;
        app.previewReady = false;
    }

    void HidePeek(AppState& app)
    {
        StopAndClearPreview(app);
        if (app.standaloneMode)
        {
            app.requestQuit = true;
            return;
        }
        app.isVisible = false;
        app.modalOpen = false;
        ShowWindow(app.hwnd, SW_HIDE);
    }

    void StartLoadCurrentItem(AppState& app, uint32_t requestedPdfPage = 0, bool resetZoom = true)
    {
        StopAndClearPreview(app);
        if (app.items.empty())
        {
            app.activePath.clear();
            app.activeError = L"No item selected.";
            app.needsRender = true;
            return;
        }
        if (app.currentIndex >= app.items.size())
        {
            app.currentIndex = app.items.size() - 1;
        }
        if (resetZoom)
        {
            app.zoom = 1.0f;
            app.pdfPageIndex = 0;
            app.pdfPageCount = 0;
        }
        else
        {
            app.pdfPageIndex = requestedPdfPage;
        }

        const std::filesystem::path target = app.items[app.currentIndex];
        const peek::PeekKind kind = peek::ClassifyFile(target);
        app.activePath = target;
        app.activeKind = kind;
        app.loading = true;
        app.needsRender = true;

        const uint64_t gen = app.generation.load(std::memory_order_acquire);

        // Media playback runs on the UI thread via MediaEngineHost child HWND.
        if (kind == peek::PeekKind::MediaVideo || kind == peek::PeekKind::MediaAudio)
        {
            std::error_code ec;
            app.activeFileSize = std::filesystem::file_size(target, ec);
            app.activeTypeName = peek::QueryShellTypeName(target);
            if (app.activeTypeName.empty()) app.activeTypeName = peek::PeekKindLabel(kind);
            app.activeModified = FormatFileTime(target);
            app.loading = false;
            app.previewReady = true;
            if (app.mediaHost.Initialize(app.hwnd) && app.mediaHost.Open(target, true))
            {
                app.mediaActive = true;
                if (kind == peek::PeekKind::MediaVideo && app.lastCanvasRect.right > app.lastCanvasRect.left)
                {
                    app.mediaHost.SetBounds(app.lastCanvasRect);
                    app.mediaHost.Show(!app.modalOpen);
                }
            }
            else
            {
                app.activeError = L"Unable to initialize media playback.";
            }
            app.needsRender = true;
            return;
        }

        // Unsupported files try native Shell IPreviewHandler first on STA UI thread.
        if (kind == peek::PeekKind::Unsupported)
        {
            std::error_code ec;
            app.activeFileSize = std::filesystem::file_size(target, ec);
            app.activeTypeName = peek::QueryShellTypeName(target);
            if (app.activeTypeName.empty()) app.activeTypeName = L"File";
            app.activeModified = FormatFileTime(target);

            if (app.shellHost.Initialize(app.hwnd))
            {
                RECT rc = app.lastCanvasRect;
                if (rc.right <= rc.left) rc = { 0, 56, 800, 600 };
                if (app.shellHost.TryOpen(target, rc))
                {
                    app.shellActive = true;
                    app.loading = false;
                    app.previewReady = true;
                    app.shellHost.Show(!app.modalOpen);
                    app.needsRender = true;
                    return;
                }
            }
        }

        // Async worker for decoding/parsing/rendering.
        app.workerThread = std::jthread([&app, target, kind, gen, requestedPdfPage](std::stop_token st) {
            const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            auto payload = std::make_unique<PreviewPayload>();
            payload->generation = gen;
            payload->path = target;
            payload->kind = kind;

            std::error_code ec;
            if (kind != peek::PeekKind::Folder && kind != peek::PeekKind::Drive)
            {
                payload->fileSize = std::filesystem::file_size(target, ec);
            }
            payload->typeName = peek::QueryShellTypeName(target);
            if (payload->typeName.empty())
            {
                payload->typeName = peek::PeekKindLabel(kind);
            }
            payload->modifiedStr = FormatFileTime(target);

            if (st.stop_requested())
            {
                if (SUCCEEDED(hrCo)) CoUninitialize();
                return;
            }

            switch (kind)
            {
            case peek::PeekKind::Image:
                payload->image = peek::LoadImageRgba(target, 4096);
                payload->ok = payload->image.ok;
                payload->error = payload->image.error;
                break;

            case peek::PeekKind::Svg:
            {
                std::ifstream ifs(target, std::ios::binary);
                if (ifs)
                {
                    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
                    SvgRenderResult res = RenderSvgToBgra(bytes, 2048);
                    if (res.ok && res.image.width > 0 && res.image.height > 0)
                    {
                        BgraToRgbaInPlace(res.image.bgraPixels);
                        peek::ImageFrame f;
                        f.width = res.image.width;
                        f.height = res.image.height;
                        f.rgbaPixels = std::move(res.image.bgraPixels);
                        payload->image.ok = true;
                        payload->image.originalWidth = f.width;
                        payload->image.originalHeight = f.height;
                        payload->image.formatLabel = L"SVG";
                        payload->image.frames.push_back(std::move(f));
                        payload->ok = true;
                    }
                    else
                    {
                        payload->error = res.errorMessage.empty() ? L"SVG render failed." : res.errorMessage;
                    }
                }
                else
                {
                    payload->error = L"Unable to open SVG file.";
                }
                break;
            }

            case peek::PeekKind::Pdf:
            {
                pdf_handlers::PdfRenderEngine engine;
                if (SUCCEEDED(engine.Open(target)))
                {
                    const auto& info = engine.Info();
                    payload->pdfPageCount = info.pageCount;
                    if (info.pageCount > 0)
                    {
                        const uint32_t page = std::min(requestedPdfPage, info.pageCount - 1u);
                        payload->pdfPageIndex = page;
                        const auto sz = info.pageSizes[page];
                        const auto fitted = pdf_handlers::ComputeFittedSize(sz.width, sz.height, 1800);
                        std::vector<uint8_t> bgra;
                        uint32_t stride = 0, outW = 0, outH = 0;
                        if (SUCCEEDED(engine.RenderPageToBgra(page, fitted.width, fitted.height, bgra, stride, outW, outH)))
                        {
                            BgraToRgbaInPlace(bgra);
                            peek::ImageFrame f;
                            f.width = outW;
                            f.height = outH;
                            f.rgbaPixels = std::move(bgra);
                            payload->image.ok = true;
                            payload->image.originalWidth = outW;
                            payload->image.originalHeight = outH;
                            payload->image.formatLabel = L"PDF";
                            payload->image.frames.push_back(std::move(f));
                            payload->ok = true;
                        }
                        else
                        {
                            payload->error = L"Failed to render PDF page.";
                        }
                    }
                    else
                    {
                        payload->error = L"PDF document has no pages.";
                    }
                }
                else
                {
                    payload->error = L"Unable to open PDF document.";
                }
                break;
            }

            case peek::PeekKind::Markdown:
            {
                payload->text = peek::LoadTextDocument(target, 1024u * 1024u);
                if (payload->text.ok)
                {
                    payload->markdown = ParseMarkdownUtf8(payload->text.fullUtf8);
                    payload->ok = true;
                }
                else
                {
                    payload->error = payload->text.error;
                }
                break;
            }

            case peek::PeekKind::TextCode:
                payload->text = peek::LoadTextDocument(target);
                payload->ok = payload->text.ok;
                payload->error = payload->text.error;
                break;

            case peek::PeekKind::Archive:
                payload->zip = peek::ReadZipArchive(target);
                payload->ok = payload->zip.ok;
                payload->error = payload->zip.error;
                break;

            case peek::PeekKind::Sqlite:
                payload->sqlite = peek::ReadSqliteDatabase(target);
                payload->ok = payload->sqlite.ok;
                payload->error = payload->sqlite.error;
                break;

            case peek::PeekKind::Drive:
                payload->drive = peek::QueryDriveSummary(target);
                payload->thumb = peek::ExtractShellThumbnailRgba(target, 192);
                payload->ok = payload->drive.ok;
                if (!payload->ok) payload->error = L"Unable to read drive information.";
                break;

            case peek::PeekKind::Folder:
            case peek::PeekKind::Unsupported:
            default:
                payload->thumb = peek::ExtractShellThumbnailRgba(target, 192);
                payload->ok = true;
                break;
            }

            if (st.stop_requested() || app.generation.load(std::memory_order_acquire) != gen)
            {
                if (SUCCEEDED(hrCo)) CoUninitialize();
                return;
            }

            {
                std::scoped_lock lk(app.payloadMutex);
                app.pendingPayload = std::move(payload);
            }
            PostMessageW(app.hwnd, WM_APP_PREVIEW_READY, 0, 0);
            if (SUCCEEDED(hrCo)) CoUninitialize();
        });

        if (kind == peek::PeekKind::Folder)
        {
            app.folderScanning = true;
            app.folderThread = std::jthread([&app, target, gen](std::stop_token st) {
                auto result = std::make_unique<FolderStatsPayload>();
                result->generation = gen;
                result->stats = peek::ScanFolderStats(target, st);
                if (st.stop_requested() || app.generation.load(std::memory_order_acquire) != gen)
                {
                    return;
                }
                {
                    std::scoped_lock lk(app.payloadMutex);
                    app.pendingFolderStats = std::move(result);
                }
                PostMessageW(app.hwnd, WM_APP_FOLDER_STATS, 0, 0);
            });
        }
    }

    void ApplyPendingPayload(AppState& app)
    {
        std::unique_ptr<PreviewPayload> p;
        {
            std::scoped_lock lk(app.payloadMutex);
            p = std::move(app.pendingPayload);
        }
        if (!p || p->generation != app.generation.load(std::memory_order_acquire))
        {
            return;
        }

        app.loading = false;
        app.previewReady = true;
        app.activeTypeName = p->typeName;
        app.activeFileSize = p->fileSize;
        app.activeModified = p->modifiedStr;
        app.activeError = p->ok ? L"" : p->error;
        app.pdfPageIndex = p->pdfPageIndex;
        app.pdfPageCount = p->pdfPageCount;

        if (p->ok && !p->image.frames.empty())
        {
            app.textures.clear();
            for (const auto& f : p->image.frames)
            {
                auto tex = UploadTextureRgba(app.device.Get(), f.width, f.height, f.rgbaPixels.data(), f.delayMs);
                if (tex.srv)
                {
                    app.textures.push_back(std::move(tex));
                }
            }
            app.animFrameIndex = 0;
            app.lastAnimTick = std::chrono::steady_clock::now();
        }
        if (p->thumb.width > 0 && p->thumb.height > 0)
        {
            app.thumbTexture = UploadTextureRgba(app.device.Get(), p->thumb.width, p->thumb.height, p->thumb.rgbaPixels.data());
        }
        app.textDoc = std::move(p->text);
        app.mdDoc = std::move(p->markdown);
        app.zipInfo = std::move(p->zip);
        app.sqliteInfo = std::move(p->sqlite);
        app.selectedSqliteTable = 0;
        app.driveInfo = std::move(p->drive);
        app.needsRender = true;
    }

    void ApplyPendingFolderStats(AppState& app)
    {
        std::unique_ptr<FolderStatsPayload> fs;
        {
            std::scoped_lock lk(app.payloadMutex);
            fs = std::move(app.pendingFolderStats);
        }
        if (!fs || fs->generation != app.generation.load(std::memory_order_acquire))
        {
            return;
        }
        app.folderStats = fs->stats;
        app.folderScanning = false;
        app.needsRender = true;
    }

    void Navigate(AppState& app, int delta)
    {
        if (app.items.size() < 2) return;
        const ptrdiff_t n = static_cast<ptrdiff_t>(app.items.size());
        ptrdiff_t next = (static_cast<ptrdiff_t>(app.currentIndex) + delta) % n;
        if (next < 0) next += n;
        app.currentIndex = static_cast<size_t>(next);
        StartLoadCurrentItem(app, 0, true);
    }

    void DeleteCurrentItem(AppState& app)
    {
        if (app.items.empty()) return;
        HideNativeHosts(app);
        std::wstring from = app.items[app.currentIndex].wstring();
        from.push_back(L'\0');
        from.push_back(L'\0');

        app.modalOpen = true;
        SHFILEOPSTRUCTW op{};
        op.hwnd = app.hwnd;
        op.wFunc = FO_DELETE;
        op.pFrom = from.c_str();
        op.fFlags = FOF_ALLOWUNDO | FOF_WANTNUKEWARNING | (app.settings.confirmFileDelete ? 0 : FOF_NOCONFIRMATION);
        const int opRes = SHFileOperationW(&op);
        app.modalOpen = false;
        if (opRes == 0 && !op.fAnyOperationsAborted)
        {
            app.items.erase(app.items.begin() + static_cast<ptrdiff_t>(app.currentIndex));
            if (app.items.empty())
            {
                HidePeek(app);
            }
            else
            {
                if (app.currentIndex >= app.items.size()) app.currentIndex = app.items.size() - 1;
                StartLoadCurrentItem(app, 0, true);
            }
        }
        else if (app.shellActive && !app.modalOpen)
        {
            app.shellHost.Show(true);
        }
        else if (app.mediaActive && app.activeKind == peek::PeekKind::MediaVideo && !app.modalOpen)
        {
            app.mediaHost.Show(true);
        }
    }

    void CenterOnMonitorOf(AppState& app, HWND refHwnd)
    {
        HMONITOR mon = MonitorFromWindow(refHwnd ? refHwnd : app.hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (!GetMonitorInfoW(mon, &mi)) return;
        const int workW = mi.rcWork.right - mi.rcWork.left;
        const int workH = mi.rcWork.bottom - mi.rcWork.top;
        const int w = std::clamp(static_cast<int>(workW * 0.72), 640, 1440);
        const int h = std::clamp(static_cast<int>(workH * 0.76), 460, 960);
        const int x = mi.rcWork.left + (workW - w) / 2;
        const int y = mi.rcWork.top + (workH - h) / 2;
        SetWindowPos(app.hwnd, app.settings.alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST, x, y, w, h, SWP_NOACTIVATE);
    }

    void HandleShowEvent(AppState& app)
    {
        if (app.isVisible && GetForegroundWindow() == app.hwnd)
        {
            HidePeek(app);
            return;
        }
        const HWND fg = GetForegroundWindow();
        peek::SelectionSnapshot snap = peek::CaptureActiveSelection(fg);
        if (snap.items.empty())
        {
            return;
        }
        app.settings = peek::LoadSettings(app.settingsPath);
        ApplyWindowStyleFromSettings(app);
        app.items = std::move(snap.items);
        app.currentIndex = snap.activeIndex;
        CenterOnMonitorOf(app, fg);
        app.isVisible = true;
        ShowWindow(app.hwnd, SW_SHOW);
        SetForegroundWindow(app.hwnd);
        StartLoadCurrentItem(app, 0, true);
    }

    void FindNextInText(AppState& app, bool backwards)
    {
        if (app.textDoc.lines.empty() || app.findQuery[0] == '\0') return;
        std::string needle = app.findQuery;
        std::transform(needle.begin(), needle.end(), needle.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        const int count = static_cast<int>(app.textDoc.lines.size());
        const int start = (app.findMatchLine < 0) ? (backwards ? count - 1 : 0) : (app.findMatchLine + (backwards ? -1 : 1));
        for (int step = 0; step < count; ++step)
        {
            const int idx = ((start + (backwards ? -step : step)) % count + count) % count;
            std::string hay = app.textDoc.lines[static_cast<size_t>(idx)].text;
            std::transform(hay.begin(), hay.end(), hay.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (hay.find(needle) != std::string::npos)
            {
                app.findMatchLine = idx;
                app.pendingScrollToLine = true;
                app.needsRender = true;
                return;
            }
        }
    }

    ImVec4 TokenColor(peek::TokenKind kind) noexcept
    {
        switch (kind)
        {
        case peek::TokenKind::Keyword: return ImVec4(0.36f, 0.65f, 0.98f, 1.0f);
        case peek::TokenKind::String: return ImVec4(0.84f, 0.60f, 0.45f, 1.0f);
        case peek::TokenKind::Comment: return ImVec4(0.45f, 0.65f, 0.42f, 1.0f);
        case peek::TokenKind::Number: return ImVec4(0.71f, 0.81f, 0.66f, 1.0f);
        case peek::TokenKind::Preprocessor: return ImVec4(0.78f, 0.55f, 0.85f, 1.0f);
        case peek::TokenKind::Plain:
        default: return ImVec4(0.90f, 0.90f, 0.92f, 1.0f);
        }
    }

    void RenderTokenizedLine(const peek::TextLine& line)
    {
        if (line.tokens.empty())
        {
            ImGui::TextUnformatted(line.text.c_str(), line.text.c_str() + line.text.size());
            return;
        }
        size_t pos = 0;
        const size_t n = line.text.size();
        for (const auto& tok : line.tokens)
        {
            if (tok.start > pos && tok.start <= n)
            {
                ImGui::TextUnformatted(line.text.c_str() + pos, line.text.c_str() + tok.start);
                ImGui::SameLine(0.0f, 0.0f);
            }
            const size_t end = std::min<size_t>(n, static_cast<size_t>(tok.start) + tok.length);
            if (end > tok.start)
            {
                ImGui::PushStyleColor(ImGuiCol_Text, TokenColor(tok.kind));
                ImGui::TextUnformatted(line.text.c_str() + tok.start, line.text.c_str() + end);
                ImGui::PopStyleColor();
                ImGui::SameLine(0.0f, 0.0f);
            }
            pos = end;
        }
        if (pos < n)
        {
            ImGui::TextUnformatted(line.text.c_str() + pos, line.text.c_str() + n);
        }
        else
        {
            ImGui::NewLine();
        }
    }

    void RenderMarkdownSpans(const std::vector<MarkdownInlineSpan>& spans, float scale = 1.0f)
    {
        if (spans.empty())
        {
            ImGui::NewLine();
            return;
        }
        ImGui::SetWindowFontScale(scale);
        bool first = true;
        for (const auto& sp : spans)
        {
            if (!first) ImGui::SameLine(0.0f, 0.0f);
            first = false;
            const std::string utf8 = WideToUtf8(sp.text);
            int pushed = 0;
            if (HasInlineStyle(sp.style, MarkdownInlineStyle::Code))
            {
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.72f, 0.45f, 1.0f));
                ++pushed;
            }
            else if (HasInlineStyle(sp.style, MarkdownInlineStyle::Link))
            {
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.38f, 0.70f, 1.0f, 1.0f));
                ++pushed;
            }
            else if (HasInlineStyle(sp.style, MarkdownInlineStyle::Bold))
            {
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
                ++pushed;
            }
            ImGui::TextUnformatted(utf8.c_str(), utf8.c_str() + utf8.size());
            if (pushed > 0) ImGui::PopStyleColor(pushed);
        }
        ImGui::SetWindowFontScale(1.0f);
    }

    void RenderImageCanvas(AppState& app, const GpuTexture& tex)
    {
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        if (avail.x <= 1.0f || avail.y <= 1.0f || !tex.srv) return;
        const float fitScale = std::min(avail.x / static_cast<float>(tex.width), avail.y / static_cast<float>(tex.height));
        const float scale = (app.zoom <= 1.001f && app.zoom >= 0.999f) ? std::min(fitScale, 1.0f) : (fitScale * app.zoom);
        const float drawW = static_cast<float>(tex.width) * scale;
        const float drawH = static_cast<float>(tex.height) * scale;

        if (drawW < avail.x) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (avail.x - drawW) * 0.5f);
        if (drawH < avail.y) ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (avail.y - drawH) * 0.5f);
        ImGui::Image(reinterpret_cast<ImTextureID>(tex.srv.Get()), ImVec2(drawW, drawH));
    }

    void RenderUi(AppState& app)
    {
        ImGuiViewport* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(vp->Pos);
        ImGui::SetNextWindowSize(vp->Size);
        const ImGuiWindowFlags rootFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
        ImGui::Begin("##PeekRoot", nullptr, rootFlags);

        // Top toolbar
        const std::string fileName = app.activePath.empty() ? "Peek" : WideToUtf8(app.activePath.filename().wstring());
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(fileName.c_str());
        ImGui::SameLine();
        if (app.items.size() > 1)
        {
            ImGui::TextDisabled("(%zu / %zu)", app.currentIndex + 1, app.items.size());
            ImGui::SameLine();
        }
        const std::string typeUtf8 = WideToUtf8(app.activeTypeName);
        if (app.activeKind == peek::PeekKind::Folder || app.activeKind == peek::PeekKind::Drive)
        {
            ImGui::TextDisabled("• %s", typeUtf8.c_str());
        }
        else
        {
            ImGui::TextDisabled("• %s • %s", typeUtf8.c_str(), FormatBytes(app.activeFileSize).c_str());
        }

        // Right-aligned toolbar buttons
        const float btnAreaW = 360.0f * app.dpiScale;
        const float rightX = std::max(ImGui::GetCursorPosX() + 16.0f, ImGui::GetWindowWidth() - btnAreaW);
        ImGui::SameLine(rightX);
        if (app.items.size() > 1)
        {
            if (ImGui::Button("<")) Navigate(app, -1);
            ImGui::SameLine();
            if (ImGui::Button(">")) Navigate(app, 1);
            ImGui::SameLine();
        }
        const char* pinLabel = app.settings.alwaysOnTop ? "Pinned" : "Pin";
        if (ImGui::Button(pinLabel))
        {
            app.settings.alwaysOnTop = !app.settings.alwaysOnTop;
            ApplyWindowStyleFromSettings(app);
            peek::SaveSettings(app.settingsPath, app.settings);
        }
        ImGui::SameLine();
        if (ImGui::Button("Open") && !app.activePath.empty())
        {
            ShellExecuteW(app.hwnd, L"open", app.activePath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        ImGui::SameLine();
        if (ImGui::Button("Copy") && !app.activePath.empty())
        {
            CopyTextToClipboard(app.hwnd, app.activePath.wstring());
        }
        ImGui::SameLine();
        if (ImGui::Button("Delete") && !app.activePath.empty())
        {
            DeleteCurrentItem(app);
        }
        ImGui::SameLine();
        if (ImGui::Button("Close"))
        {
            HidePeek(app);
        }

        ImGui::Separator();

        // Optional PDF / Image zoom bar or Text find bar
        if (app.activeKind == peek::PeekKind::Pdf && app.pdfPageCount > 0)
        {
            if (ImGui::Button("Prev Page") && app.pdfPageIndex > 0)
                StartLoadCurrentItem(app, app.pdfPageIndex - 1, false);
            ImGui::SameLine();
            ImGui::Text("Page %u / %u", app.pdfPageIndex + 1, app.pdfPageCount);
            ImGui::SameLine();
            if (ImGui::Button("Next Page") && app.pdfPageIndex + 1 < app.pdfPageCount)
                StartLoadCurrentItem(app, app.pdfPageIndex + 1, false);
            ImGui::SameLine();
            if (ImGui::Button("-")) app.zoom = std::max(0.25f, app.zoom * 0.8f);
            ImGui::SameLine();
            ImGui::Text("%.0f%%", static_cast<double>(app.zoom) * 100.0);
            ImGui::SameLine();
            if (ImGui::Button("+")) app.zoom = std::min(5.0f, app.zoom * 1.25f);
            ImGui::SameLine();
            if (ImGui::Button("Fit")) app.zoom = 1.0f;
            ImGui::Separator();
        }
        else if ((app.activeKind == peek::PeekKind::Image || app.activeKind == peek::PeekKind::Svg) && !app.textures.empty())
        {
            ImGui::TextDisabled("%u x %u px", app.textures[0].width, app.textures[0].height);
            ImGui::SameLine();
            if (ImGui::Button("-")) app.zoom = std::max(0.25f, app.zoom * 0.8f);
            ImGui::SameLine();
            ImGui::Text("%.0f%%", static_cast<double>(app.zoom) * 100.0);
            ImGui::SameLine();
            if (ImGui::Button("+")) app.zoom = std::min(8.0f, app.zoom * 1.25f);
            ImGui::SameLine();
            if (ImGui::Button("Fit")) app.zoom = 1.0f;
            ImGui::Separator();
        }
        else if (app.activeKind == peek::PeekKind::TextCode && app.showFindBar)
        {
            if (app.focusFindInput)
            {
                ImGui::SetKeyboardFocusHere();
                app.focusFindInput = false;
            }
            if (ImGui::InputText("Find", app.findQuery, ARRAYSIZE(app.findQuery), ImGuiInputTextFlags_EnterReturnsTrue))
            {
                FindNextInText(app, false);
            }
            ImGui::SameLine();
            if (ImGui::Button("Prev")) FindNextInText(app, true);
            ImGui::SameLine();
            if (ImGui::Button("Next")) FindNextInText(app, false);
            ImGui::SameLine();
            if (ImGui::Button("x")) app.showFindBar = false;
            ImGui::Separator();
        }

        // Main preview region
        const float footerReserve = (app.activeKind == peek::PeekKind::MediaVideo || app.activeKind == peek::PeekKind::MediaAudio) ? (56.0f * app.dpiScale) : 0.0f;
        const ImVec2 canvasMin = ImGui::GetCursorScreenPos();
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const float canvasH = std::max(40.0f, avail.y - footerReserve);
        RECT canvasRc{
            static_cast<LONG>(canvasMin.x - vp->Pos.x),
            static_cast<LONG>(canvasMin.y - vp->Pos.y),
            static_cast<LONG>(canvasMin.x - vp->Pos.x + avail.x),
            static_cast<LONG>(canvasMin.y - vp->Pos.y + canvasH)
        };
        const bool rcChanged =
            canvasRc.left != app.lastCanvasRect.left || canvasRc.top != app.lastCanvasRect.top ||
            canvasRc.right != app.lastCanvasRect.right || canvasRc.bottom != app.lastCanvasRect.bottom;
        app.lastCanvasRect = canvasRc;

        if (app.shellActive)
        {
            if (rcChanged) app.shellHost.SetBounds(canvasRc);
            app.shellHost.Show(!app.modalOpen);
            ImGui::Dummy(ImVec2(avail.x, canvasH));
        }
        else if (app.mediaActive && app.activeKind == peek::PeekKind::MediaVideo)
        {
            if (rcChanged) app.mediaHost.SetBounds(canvasRc);
            app.mediaHost.Show(!app.modalOpen);
            ImGui::Dummy(ImVec2(avail.x, canvasH));
        }
        else
        {
            ImGui::BeginChild("##PeekCanvas", ImVec2(avail.x, canvasH), false, ImGuiWindowFlags_HorizontalScrollbar);
            if (app.loading)
            {
                ImGui::TextDisabled("Loading preview...");
            }
            else if (!app.activeError.empty())
            {
                const std::string errUtf8 = WideToUtf8(app.activeError);
                ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "%s", errUtf8.c_str());
            }
            else if (app.activeKind == peek::PeekKind::Image || app.activeKind == peek::PeekKind::Svg || app.activeKind == peek::PeekKind::Pdf)
            {
                if (!app.textures.empty())
                {
                    if (app.animFrameIndex >= app.textures.size()) app.animFrameIndex = 0;
                    RenderImageCanvas(app, app.textures[app.animFrameIndex]);
                }
            }
            else if (app.activeKind == peek::PeekKind::MediaAudio)
            {
                const auto ms = app.mediaHost.GetState();
                ImGui::Spacing();
                ImGui::TextUnformatted("Audio Playback");
                ImGui::TextDisabled("%s", fileName.c_str());
                if (ms.hasError) ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "%s", WideToUtf8(ms.error).c_str());
            }
            else if (app.activeKind == peek::PeekKind::TextCode)
            {
                ImGui::TextDisabled("Encoding: %s • %zu lines%s",
                    WideToUtf8(app.textDoc.encodingLabel).c_str(),
                    app.textDoc.lines.size(),
                    app.textDoc.truncated ? " (truncated at 2 MiB)" : "");
                ImGui::Separator();
                ImGuiListClipper clipper;
                clipper.Begin(static_cast<int>(app.textDoc.lines.size()));
                if (app.pendingScrollToLine && app.findMatchLine >= 0)
                {
                    ImGui::SetScrollY(static_cast<float>(app.findMatchLine) * ImGui::GetTextLineHeightWithSpacing());
                    app.pendingScrollToLine = false;
                }
                while (clipper.Step())
                {
                    for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
                    {
                        const bool isMatch = (row == app.findMatchLine);
                        if (isMatch) ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.2f, 1.0f), "%5d ", row + 1);
                        else ImGui::TextDisabled("%5d ", row + 1);
                        ImGui::SameLine();
                        RenderTokenizedLine(app.textDoc.lines[static_cast<size_t>(row)]);
                    }
                }
            }
            else if (app.activeKind == peek::PeekKind::Markdown)
            {
                for (const auto& blk : app.mdDoc.blocks)
                {
                    switch (blk.type)
                    {
                    case MarkdownBlockType::Heading:
                    {
                        const float sc = (blk.headingLevel == 1) ? 1.55f : (blk.headingLevel == 2 ? 1.3f : 1.15f);
                        RenderMarkdownSpans(blk.spans, sc);
                        ImGui::Separator();
                        break;
                    }
                    case MarkdownBlockType::CodeBlock:
                    {
                        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.14f, 0.15f, 0.17f, 1.0f));
                        const std::string code = WideToUtf8(blk.codeText);
                        ImGui::TextWrapped("%s", code.c_str());
                        ImGui::PopStyleColor();
                        ImGui::Spacing();
                        break;
                    }
                    case MarkdownBlockType::HorizontalRule:
                        ImGui::Separator();
                        break;
                    case MarkdownBlockType::ListItem:
                        ImGui::Indent(static_cast<float>(blk.listDepth + 1) * 16.0f * app.dpiScale);
                        ImGui::TextUnformatted(blk.listKind == MarkdownListKind::Task ? (blk.taskChecked ? "[x]" : "[ ]") : "•");
                        ImGui::SameLine();
                        RenderMarkdownSpans(blk.spans);
                        ImGui::Unindent(static_cast<float>(blk.listDepth + 1) * 16.0f * app.dpiScale);
                        break;
                    case MarkdownBlockType::Blockquote:
                        ImGui::Indent(16.0f * app.dpiScale);
                        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.75f, 0.78f, 0.82f, 1.0f));
                        RenderMarkdownSpans(blk.spans);
                        ImGui::PopStyleColor();
                        ImGui::Unindent(16.0f * app.dpiScale);
                        break;
                    case MarkdownBlockType::Table:
                        if (!blk.tableHeader.empty() && ImGui::BeginTable("##mdtbl", static_cast<int>(blk.tableHeader.size()), ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchSame))
                        {
                            for (const auto& cell : blk.tableHeader)
                            {
                                ImGui::TableSetupColumn("");
                                (void)cell;
                            }
                            ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
                            for (size_t c = 0; c < blk.tableHeader.size(); ++c)
                            {
                                ImGui::TableSetColumnIndex(static_cast<int>(c));
                                RenderMarkdownSpans(blk.tableHeader[c].spans);
                            }
                            for (const auto& row : blk.tableRows)
                            {
                                ImGui::TableNextRow();
                                for (size_t c = 0; c < blk.tableHeader.size() && c < row.size(); ++c)
                                {
                                    ImGui::TableSetColumnIndex(static_cast<int>(c));
                                    RenderMarkdownSpans(row[c].spans);
                                }
                            }
                            ImGui::EndTable();
                        }
                        break;
                    case MarkdownBlockType::Paragraph:
                    default:
                        RenderMarkdownSpans(blk.spans);
                        ImGui::Spacing();
                        break;
                    }
                }
            }
            else if (app.activeKind == peek::PeekKind::Archive)
            {
                ImGui::TextDisabled("%llu entries • %s uncompressed (%s compressed)%s",
                    static_cast<unsigned long long>(app.zipInfo.totalEntries),
                    FormatBytes(app.zipInfo.totalUncompressedBytes).c_str(),
                    FormatBytes(app.zipInfo.totalCompressedBytes).c_str(),
                    app.zipInfo.truncated ? " (truncated)" : "");
                if (ImGui::BeginTable("##zip", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY))
                {
                    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
                    ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, 100.0f * app.dpiScale);
                    ImGui::TableSetupColumn("Compressed", ImGuiTableColumnFlags_WidthFixed, 110.0f * app.dpiScale);
                    ImGui::TableHeadersRow();
                    for (const auto& e : app.zipInfo.entries)
                    {
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);
                        ImGui::TextUnformatted(e.nameUtf8.c_str());
                        ImGui::TableSetColumnIndex(1);
                        ImGui::TextUnformatted(e.isDirectory ? "<dir>" : FormatBytes(e.uncompressedSize).c_str());
                        ImGui::TableSetColumnIndex(2);
                        ImGui::TextUnformatted(e.isDirectory ? "-" : FormatBytes(e.compressedSize).c_str());
                    }
                    ImGui::EndTable();
                }
            }
            else if (app.activeKind == peek::PeekKind::Sqlite)
            {
                if (app.sqliteInfo.tables.empty())
                {
                    ImGui::TextDisabled("Database contains no user tables.");
                }
                else
                {
                    if (app.selectedSqliteTable >= static_cast<int>(app.sqliteInfo.tables.size())) app.selectedSqliteTable = 0;
                    const auto& cur = app.sqliteInfo.tables[static_cast<size_t>(app.selectedSqliteTable)];
                    if (ImGui::BeginCombo("Table", cur.nameUtf8.c_str()))
                    {
                        for (int i = 0; i < static_cast<int>(app.sqliteInfo.tables.size()); ++i)
                        {
                            const bool sel = (i == app.selectedSqliteTable);
                            if (ImGui::Selectable(app.sqliteInfo.tables[static_cast<size_t>(i)].nameUtf8.c_str(), sel))
                            {
                                app.selectedSqliteTable = i;
                            }
                        }
                        ImGui::EndCombo();
                    }
                    ImGui::SameLine();
                    ImGui::TextDisabled("%lld rows (showing up to %zu)", static_cast<long long>(cur.rowCount), cur.rows.size());
                    if (!cur.columns.empty() && ImGui::BeginTable("##sqlite", static_cast<int>(cur.columns.size()), ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY))
                    {
                        for (const auto& col : cur.columns) ImGui::TableSetupColumn(col.c_str());
                        ImGui::TableHeadersRow();
                        for (const auto& row : cur.rows)
                        {
                            ImGui::TableNextRow();
                            for (size_t c = 0; c < cur.columns.size() && c < row.size(); ++c)
                            {
                                ImGui::TableSetColumnIndex(static_cast<int>(c));
                                ImGui::TextUnformatted(row[c].c_str());
                            }
                        }
                        ImGui::EndTable();
                    }
                }
            }
            else if (app.activeKind == peek::PeekKind::Drive || app.activeKind == peek::PeekKind::Folder || app.activeKind == peek::PeekKind::Unsupported)
            {
                if (app.thumbTexture.srv)
                {
                    ImGui::Image(reinterpret_cast<ImTextureID>(app.thumbTexture.srv.Get()), ImVec2(128.0f * app.dpiScale, 128.0f * app.dpiScale));
                    ImGui::SameLine();
                }
                ImGui::BeginGroup();
                ImGui::TextUnformatted(fileName.c_str());
                ImGui::TextDisabled("Type: %s", typeUtf8.c_str());
                ImGui::TextDisabled("Path: %s", WideToUtf8(app.activePath.wstring()).c_str());
                if (!app.activeModified.empty()) ImGui::TextDisabled("Modified: %s", app.activeModified.c_str());
                if (app.activeKind == peek::PeekKind::Drive && app.driveInfo.ok)
                {
                    ImGui::Spacing();
                    ImGui::Text("Volume: %s (%s)", WideToUtf8(app.driveInfo.volumeLabel).c_str(), WideToUtf8(app.driveInfo.fileSystem).c_str());
                    ImGui::Text("Used: %s / %s (Free: %s)", FormatBytes(app.driveInfo.usedBytes).c_str(), FormatBytes(app.driveInfo.totalBytes).c_str(), FormatBytes(app.driveInfo.freeBytes).c_str());
                    const float frac = app.driveInfo.totalBytes > 0 ? static_cast<float>(static_cast<double>(app.driveInfo.usedBytes) / static_cast<double>(app.driveInfo.totalBytes)) : 0.0f;
                    ImGui::ProgressBar(frac, ImVec2(320.0f * app.dpiScale, 0.0f));
                }
                else if (app.activeKind == peek::PeekKind::Folder)
                {
                    ImGui::Spacing();
                    if (app.folderScanning)
                    {
                        ImGui::TextDisabled("Scanning folder contents...");
                    }
                    else if (app.folderStats.ok)
                    {
                        ImGui::Text("%llu files, %llu folders • %s%s",
                            static_cast<unsigned long long>(app.folderStats.fileCount),
                            static_cast<unsigned long long>(app.folderStats.folderCount),
                            FormatBytes(app.folderStats.totalBytes).c_str(),
                            app.folderStats.truncated ? " (partial)" : "");
                    }
                }
                else
                {
                    ImGui::Spacing();
                    ImGui::Text("Size: %s", FormatBytes(app.activeFileSize).c_str());
                    if (ImGui::Button("Open with default app"))
                    {
                        ShellExecuteW(app.hwnd, L"open", app.activePath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                    }
                }
                ImGui::EndGroup();
            }
            ImGui::EndChild();
        }

        // Media transport footer
        if (app.mediaActive)
        {
            ImGui::Separator();
            const auto ms = app.mediaHost.GetState();
            if (ImGui::Button(ms.playing ? "Pause" : "Play"))
            {
                app.mediaHost.TogglePlayPause();
            }
            ImGui::SameLine();
            float pos = static_cast<float>(ms.positionSec);
            const float dur = static_cast<float>(std::max(ms.durationSec, 0.1));
            ImGui::SetNextItemWidth(std::max(120.0f, ImGui::GetContentRegionAvail().x - 240.0f * app.dpiScale));
            if (ImGui::SliderFloat("##seek", &pos, 0.0f, dur, ""))
            {
                app.mediaHost.Seek(static_cast<double>(pos));
            }
            ImGui::SameLine();
            ImGui::Text("%s / %s", FormatTime(ms.positionSec).c_str(), FormatTime(ms.durationSec).c_str());
            ImGui::SameLine();
            if (ImGui::Button(ms.muted ? "Unmute" : "Mute"))
            {
                app.mediaHost.SetMuted(!ms.muted);
            }
        }

        ImGui::End();
    }

    void RenderFrame(AppState& app)
    {
        if (!app.isVisible || !app.device || !app.swapChain || !app.rtv) return;
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        RenderUi(app);
        ImGui::Render();

        const float clear[4] = { 0.11f, 0.11f, 0.12f, 1.0f };
        ID3D11RenderTargetView* rtv = app.rtv.Get();
        app.context->OMSetRenderTargets(1, &rtv, nullptr);
        app.context->ClearRenderTargetView(rtv, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        app.swapChain->Present(1, 0);
        app.needsRender = false;
    }

    LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        auto* app = reinterpret_cast<AppState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam))
        {
            if (app) app->needsRender = true;
            return 1;
        }
        if (!app) return DefWindowProcW(hwnd, msg, wParam, lParam);

        switch (msg)
        {
        case WM_APP_PREVIEW_READY:
            ApplyPendingPayload(*app);
            return 0;
        case WM_APP_FOLDER_STATS:
            ApplyPendingFolderStats(*app);
            return 0;
        case WM_SIZE:
            if (wParam != SIZE_MINIMIZED && app->swapChain && LOWORD(lParam) > 0 && HIWORD(lParam) > 0)
            {
                ReleaseRtv(*app);
                app->swapChain->ResizeBuffers(0, LOWORD(lParam), HIWORD(lParam), DXGI_FORMAT_UNKNOWN, 0);
                CreateRtv(*app);
                app->needsRender = true;
            }
            return 0;
        case WM_DPICHANGED:
        {
            const float newScale = static_cast<float>(HIWORD(wParam)) / 96.0f;
            if (std::fabs(newScale - app->dpiScale) > 0.01f)
            {
                app->dpiScale = newScale;
                ApplyImGuiTheme(app->dpiScale);
            }
            const auto* suggested = reinterpret_cast<const RECT*>(lParam);
            if (suggested)
            {
                SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, suggested->right - suggested->left, suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
            }
            app->needsRender = true;
            return 0;
        }
        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE && app->isVisible && !app->standaloneMode && !app->modalOpen &&
                app->settings.closeAfterLosingFocus && !app->settings.alwaysOnTop)
            {
                HidePeek(*app);
            }
            return 0;
        case WM_KEYDOWN:
        {
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool typingInFind = app->showFindBar && ImGui::GetIO().WantTextInput;
            if (wParam == VK_ESCAPE)
            {
                if (app->showFindBar) { app->showFindBar = false; app->needsRender = true; }
                else HidePeek(*app);
                return 0;
            }
            if (ctrl && wParam == 'F' && app->activeKind == peek::PeekKind::TextCode)
            {
                app->showFindBar = true;
                app->focusFindInput = true;
                app->needsRender = true;
                return 0;
            }
            if (!typingInFind)
            {
                if (wParam == VK_LEFT) { Navigate(*app, -1); return 0; }
                if (wParam == VK_RIGHT) { Navigate(*app, 1); return 0; }
                if (wParam == VK_SPACE && app->mediaActive) { app->mediaHost.TogglePlayPause(); app->needsRender = true; return 0; }
                if (wParam == VK_DELETE) { DeleteCurrentItem(*app); return 0; }
                if (wParam == VK_PRIOR && app->activeKind == peek::PeekKind::Pdf && app->pdfPageIndex > 0)
                {
                    StartLoadCurrentItem(*app, app->pdfPageIndex - 1, false);
                    return 0;
                }
                if (wParam == VK_NEXT && app->activeKind == peek::PeekKind::Pdf && app->pdfPageIndex + 1 < app->pdfPageCount)
                {
                    StartLoadCurrentItem(*app, app->pdfPageIndex + 1, false);
                    return 0;
                }
                if (ctrl && (wParam == VK_OEM_PLUS || wParam == VK_ADD))
                {
                    app->zoom = std::min(8.0f, app->zoom * 1.25f);
                    app->needsRender = true;
                    return 0;
                }
                if (ctrl && (wParam == VK_OEM_MINUS || wParam == VK_SUBTRACT))
                {
                    app->zoom = std::max(0.25f, app->zoom * 0.8f);
                    app->needsRender = true;
                    return 0;
                }
                if (ctrl && (wParam == '0' || wParam == VK_NUMPAD0))
                {
                    app->zoom = 1.0f;
                    app->needsRender = true;
                    return 0;
                }
            }
            break;
        }
        case WM_CLOSE:
            HidePeek(*app);
            return 0;
        case WM_DESTROY:
            StopAndClearPreview(*app);
            PostQuitMessage(0);
            return 0;
        default:
            break;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int)
{
    const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    LoggerHelpers::init_logger(L"Peek", L"PeekUI", "peek");

    AppState app;
    app.settingsPath = peek::GetDefaultSettingsPath();
    app.settings = peek::LoadSettings(app.settingsPath);

    DWORD runnerPid = 0;
    std::vector<std::filesystem::path> cliFiles;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv)
    {
        for (int i = 1; i < argc; ++i)
        {
            const std::wstring_view arg(argv[i]);
            if (arg == L"--runner-pid" && i + 1 < argc)
            {
                runnerPid = static_cast<DWORD>(_wtoi(argv[++i]));
            }
            else if (!arg.empty())
            {
                cliFiles.emplace_back(arg);
            }
        }
        LocalFree(argv);
    }

    if (!cliFiles.empty())
    {
        app.standaloneMode = true;
        app.items = std::move(cliFiles);
        app.currentIndex = 0;
    }
    else
    {
        app.showEvent.reset(CreateEventW(nullptr, FALSE, FALSE, CommonSharedConstants::SHOW_PEEK_SHARED_EVENT));
        app.terminateEvent.reset(CreateEventW(nullptr, FALSE, FALSE, CommonSharedConstants::TERMINATE_PEEK_SHARED_EVENT));
        if (runnerPid != 0)
        {
            app.runnerProcess.reset(OpenProcess(SYNCHRONIZE, FALSE, runnerPid));
        }
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_PEEK));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kWindowClass;
    RegisterClassExW(&wc);

    app.hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW,
        kWindowClass,
        kWindowTitle,
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 1024, 720,
        nullptr, nullptr, hInstance, nullptr);
    if (!app.hwnd)
    {
        if (SUCCEEDED(hrCo)) CoUninitialize();
        return 1;
    }
    SetWindowLongPtrW(app.hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&app));

    BOOL dark = TRUE;
    DwmSetWindowAttribute(app.hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));

    const UINT dpi = GetDpiForWindow(app.hwnd);
    app.dpiScale = (dpi > 0) ? (static_cast<float>(dpi) / 96.0f) : 1.0f;

    if (!InitD3D(app, app.hwnd))
    {
        DestroyWindow(app.hwnd);
        if (SUCCEEDED(hrCo)) CoUninitialize();
        return 1;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    ImGui_ImplWin32_Init(app.hwnd);
    ImGui_ImplDX11_Init(app.device.Get(), app.context.Get());
    ApplyImGuiTheme(app.dpiScale);
    ApplyWindowStyleFromSettings(app);

    if (app.standaloneMode)
    {
        CenterOnMonitorOf(app, nullptr);
        app.isVisible = true;
        ShowWindow(app.hwnd, SW_SHOW);
        SetForegroundWindow(app.hwnd);
        StartLoadCurrentItem(app, 0, true);
    }

    std::vector<HANDLE> waitHandles;
    while (!app.requestQuit)
    {
        waitHandles.clear();
        size_t showIdx = SIZE_MAX, termIdx = SIZE_MAX, runnerIdx = SIZE_MAX;
        if (app.showEvent) { showIdx = waitHandles.size(); waitHandles.push_back(app.showEvent.get()); }
        if (app.terminateEvent) { termIdx = waitHandles.size(); waitHandles.push_back(app.terminateEvent.get()); }
        if (app.runnerProcess) { runnerIdx = waitHandles.size(); waitHandles.push_back(app.runnerProcess.get()); }

        DWORD timeoutMs = INFINITE;
        if (app.isVisible)
        {
            if (app.needsRender || app.loading || app.folderScanning) timeoutMs = 16;
            else if (app.textures.size() > 1)
            {
                const uint32_t d = app.textures[app.animFrameIndex % app.textures.size()].delayMs;
                timeoutMs = std::clamp<DWORD>(d, 20, 250);
            }
            else if (app.mediaActive) timeoutMs = 200;
        }

        const DWORD waitRes = MsgWaitForMultipleObjects(
            static_cast<DWORD>(waitHandles.size()),
            waitHandles.empty() ? nullptr : waitHandles.data(),
            FALSE,
            timeoutMs,
            QS_ALLINPUT);

        if (waitRes >= WAIT_OBJECT_0 && waitRes < WAIT_OBJECT_0 + waitHandles.size())
        {
            const size_t idx = waitRes - WAIT_OBJECT_0;
            if (idx == termIdx || idx == runnerIdx)
            {
                app.requestQuit = true;
                break;
            }
            if (idx == showIdx)
            {
                HandleShowEvent(app);
            }
        }

        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT)
            {
                app.requestQuit = true;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            app.needsRender = true;
        }
        if (app.requestQuit) break;

        if (app.isVisible)
        {
            if (app.textures.size() > 1)
            {
                const auto now = std::chrono::steady_clock::now();
                const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - app.lastAnimTick).count();
                const uint32_t delay = app.textures[app.animFrameIndex % app.textures.size()].delayMs;
                if (elapsedMs >= delay)
                {
                    app.animFrameIndex = (app.animFrameIndex + 1) % app.textures.size();
                    app.lastAnimTick = now;
                    app.needsRender = true;
                }
            }
            if (app.mediaActive)
            {
                app.needsRender = true;
            }
            if (app.needsRender)
            {
                RenderFrame(app);
            }
        }
    }

    StopAndClearPreview(app);
    app.mediaHost.Shutdown();
    app.shellHost.Shutdown();
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    ReleaseRtv(app);
    app.swapChain.Reset();
    app.context.Reset();
    app.device.Reset();
    DestroyWindow(app.hwnd);
    if (SUCCEEDED(hrCo)) CoUninitialize();
    return 0;
}
