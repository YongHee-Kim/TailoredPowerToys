# Spec: File Explorer Add-ons Core + Native PDF Handlers (`T3.1`)

## Scope & Constraints
- **Allowed directories:**
  - `src/modules/previewpane/powerpreview/`
  - `src/modules/previewpane/FileExplorerDllExporter/`
  - `src/modules/previewpane/PdfHandlers/`
  - `src/modules/previewpane/PdfHandlers.UnitTests/`
- **Do NOT modify:** `PowerToys.slnx`, `TASKBOARD.md`, `docs/`, `src/common/`, `src/runner/`, `SvgHandlers/`, `MarkdownPreviewHandler/`, `SvgMarkdown.UnitTests/`, or other modules.
- **Target OS & Arch:** Windows 11 only (`10.0.22000.0` min, `10.0.26100.0` SDK), `x64` and `ARM64` only. No `Win32` configs, no Win10 shims, no x86/x64-only intrinsics/asm, clean 64-bit casts (`uintptr_t`/`INT_PTR`/`LONG_PTR`).
- **Pure native C++23 (`stdcpplatest`, `/W4 /WX`).** Zero C#, zero .NET, zero WebView2, zero new third-party dependencies.

## Scoped Handlers (5 Total)
1. SVG Preview Handler: `{FCDD4EED-41AA-492F-8A84-31A1546226E0}` → `PowerToys.SvgPreviewHandler.exe` (`CommonSharedConstants::SVG_PREVIEW_RESIZE_EVENT`)
2. SVG Thumbnail Provider: `{10144713-1526-46C9-88DA-1FB52807A9FF}` → `PowerToys.SvgThumbnailProvider.exe` (`SvgThumbnail-Temp`, `.svg`)
3. Markdown Preview Handler: `{60789D87-9C3C-44AF-B18C-3DE2C2820ED3}` → `PowerToys.MarkdownPreviewHandler.exe` (`CommonSharedConstants::MARKDOWN_PREVIEW_RESIZE_EVENT`)
4. PDF Preview Handler: `{A5A41CC7-02CB-41D4-8C9B-9087040D6098}` → `PowerToys.PdfPreviewHandler.exe` (`CommonSharedConstants::PDF_PREVIEW_RESIZE_EVENT`)
5. PDF Thumbnail Provider: `{D8BB9942-93BD-412D-87E4-33FAB214DC1A}` → `PowerToys.PdfThumbnailProvider.exe` (`PdfThumbnail-Temp`, `.pdf`)

Excluded (do NOT register or instantiate): Monaco, Gcode, Bgcode, QOI, STL.

## Projects & GUIDs

### 1. `src/modules/previewpane/powerpreview/powerpreview.vcxproj`
- Existing GUID: `{217df501-135c-4e38-bfc8-99d4821032ea}`
- Output: `$(RepoRoot)$(Platform)\$(Configuration)\PowerToys.powerpreview.dll`
- Ensure NO `Win32` configs, NO `SpectreMitigation`, `-NoProfile` on `convert-resx-to-rc.ps1`, clean under `/W4 /WX`.
- Update `powerpreview.cpp` (and `powerpreview.h` as needed):
  - Trim `m_fileExplorerModules` to ONLY the 5 scoped handlers:
    - `svg-previewer-toggle-setting` (`getSvgPreviewHandlerChangeSet`)
    - `svg-thumbnail-toggle-setting` (`getSvgThumbnailHandlerChangeSet`)
    - `md-previewer-toggle-setting` (`getMdPreviewHandlerChangeSet`)
    - `pdf-previewer-toggle-setting` (`getPdfPreviewHandlerChangeSet`)
    - `pdf-thumbnail-toggle-setting` (`getPdfThumbnailHandlerChangeSet`)
  - Use `installPerUser = true` (HKCU — works without elevation).
  - Default ALL 5 toggles to `true` when `%LOCALAPPDATA%\Microsoft\PowerToys\File Explorer\settings.json` is missing or a toggle key is absent (and auto-create default `File Explorer\settings.json` if missing, including default SVG background keys `svg-previewer-background-color-mode = 0`, `svg-previewer-background-solid-color = "#FFFFFF"`, `svg-previewer-background-checkered-shade = 0`).
  - Watch `%LOCALAPPDATA%\Microsoft\PowerToys\File Explorer\settings.json` via `<common/SettingsAPI/FileWatcher.h>` (with self-write suppression) so direct JSON edits live-apply/unapply COM registry keys and notify Shell (`SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr)`).
  - Stop/destroy `FileWatcher` cleanly in `disable()` and `destroy()`.

### 2. `src/modules/previewpane/FileExplorerDllExporter/FileExplorerDllExporter.vcxproj`
- Existing GUID: `{f6088a11-1c9e-4420-aa90-cf7e78dd7f1c}`
- Output: `$(RepoRoot)$(Platform)\$(Configuration)\PowerToys.FileExplorerDllExporter.dll` (keep `TargetName` `PowerToys.$(ProjectName)` matching `modulesRegistry.h`).
- Remove `<WarningLevel>Level3</WarningLevel>` overrides so it inherits `Cpp.Build.props` (`/W4 /WX`, `x64`/`ARM64` only).
- Update `dllmain.cpp`: trim CLSID definitions and `DllGetClassObject` dispatch to ONLY the 5 scoped CLSIDs listed above.
- Fix `PreviewHandler.cpp`:
  - Format `m_hwndParent` cleanly for 64-bit x64/ARM64: `std::hex << reinterpret_cast<uintptr_t>(m_hwndParent)`.
  - Guard null `m_process` before `TerminateProcess` and close `m_process` + `m_resizeEvent` handles cleanly in `Unload()` and `~PreviewHandler()` (avoid double-close and handle leaks).
  - Also clean up any previous `HBRUSH` returned by `SetClassLongPtr` (or track brush to avoid leaking in `SetBackgroundColor`).
  - Fix copy-pasted `"BgcodePreviewHandler"` log messages to log `m_exeName`.
  - Release `m_punkSite` in `~PreviewHandler()` if non-null.
- Fix `ThumbnailProvider.cpp`:
  - Remove the obsolete `.WebView2` directory cleanup loop (SVG now uses pure Direct2D).
  - Load `<guid>.bmp` with `LoadImageW(nullptr, bitmapName.c_str(), IMAGE_BITMAP, 0, 0, LR_LOADFROMFILE | LR_CREATEDIBSECTION)` so 32-bit ARGB DIB sections preserve alpha for `WTSAT_ARGB`.
- Keep `ClassFactory` refcounting clean and verify `DllCanUnloadNow()` works properly.

### 3. `src/modules/previewpane/PdfHandlers/PdfPreviewHandler.vcxproj`
- New GUID: `{11a2b3c4-d5e6-4f70-8901-23456789abcd}`
- `ConfigurationType`: `Application`, `SubSystem`: `Windows`, `TargetName`: `PowerToys.PdfPreviewHandler`
- `OutDir`: `$(RepoRoot)$(Platform)\$(Configuration)\`
- References: `logger.vcxproj` (`{d9b8fc84-322a-4f9f-bbb9-20915c47ddfd}`), `SettingsAPI.vcxproj` (`{6955446d-23f7-4023-9bb3-8657f904af99}`), `Themes.vcxproj` (`{98537082-0fdb-40de-abd8-0dc5a4269bab}`), `Display.vcxproj` (`{caba8dfb-823b-4bf2-93ac-3f31984150d9}`).
- Imports: `deps\spdlog.props`, `packages\Microsoft.Windows.CppWinRT.2.0.250303.1`, `packages\Microsoft.Windows.ImplementationLibrary.1.0.260126.7` (with `packages.config`).
- Link: `d2d1.lib;dwrite.lib;d3d11.lib;dxgi.lib;windowscodecs.lib;runtimeobject.lib;shcore.lib;shlwapi.lib;shell32.lib;user32.lib;gdi32.lib;ole32.lib;uxtheme.lib;advapi32.lib`.
- **Shared pure-C++ / WinRT rendering engine (`PdfRenderEngine.h`/`.cpp` & `BmpWriter.h`/`.cpp`, `PrecompiledHeader=NotUsing`):**
  - Uses Windows 11 in-box WinRT **`Windows.Data.Pdf.PdfDocument`** (`LoadFromFileAsync` / `LoadFromStreamAsync`) — zero external PDF library!
  - `PdfDocumentInfo` (`pageCount`, per-page width/height in DIPs).
  - `RenderPageToBgra(pageIndex, targetWidth, targetHeight, outBgraPixels, outStride)` — renders via `page.RenderToStreamAsync(inMemStream, options)` with `BitmapEncoder::PngEncoderId` / default PNG stream -> WIC `IWICImagingFactory` decode to `GUID_WICPixelFormat32bppBGRA` (opaque white background, `A = 255`), returns clean `HRESULT` / `bool` on corrupt/empty/missing PDF without crashing!
  - Note: Initialize WinRT apartment cleanly in helper/entry (`winrt::init_apartment(winrt::apartment_type::multi_threaded)` or handle already-initialized `RPC_E_CHANGED_MODE` safely when called from MSTest!).
  - `ComputeFittedSize(pageW, pageH, maxDim)` -> preserves aspect ratio so max dimension == `maxDim` (clamped `[16, 4096]`).
  - `WriteBmp32(path, width, height, bgraPixels, stride)`: writes classic 40-byte `BITMAPINFOHEADER` 32-bit bottom-up BGRA BMP (`biCompression = BI_RGB`, `biSizeImage = width * height * 4`).
  - `ParsePreviewCliArgs(cmdLine)`: parses `"<filePath>" [<hwndParentHex> <left> <right> <top> <bottom>]` (64-bit `uintptr_t` hex `HWND`, supports standalone mode when `hwndParent == 0` or omitted).
- **Preview Viewer (`PowerToys.PdfPreviewHandler.exe`):**
  - Embedded mode (`hwndParent != 0` and valid window): `WS_CHILD | WS_VISIBLE | WS_VSCROLL` Direct2D scrollable window positioned inside `m_hwndParent` (`left, top, right-left, bottom-top`). Monitors `CommonSharedConstants::PDF_PREVIEW_RESIZE_EVENT` (wait thread posts resize message) and resizes cleanly to `GetClientRect(m_hwndParent)`. Exits cleanly when `!IsWindow(m_hwndParent)`.
  - Standalone mode (`hwndParent == 0` or omitted): `WS_OVERLAPPEDWINDOW` so it can be tested interactively!
  - Smooth scrolling (`WM_MOUSEWHEEL`, `WM_VSCROLL`, `Up`/`Down`/`PageUp`/`PageDown`/`Home`/`End`), zoom (`Ctrl+Wheel`, `+`, `-`, `0` reset), lazy LRU page bitmap cache (renders visible pages + 1 neighbor, caps cache e.g. 12 pages), page indicator HUD (`Page X / N`), Windows 11 dark/light theme backdrop (`WindowsColors::is_dark_mode()`).

### 4. `src/modules/previewpane/PdfHandlers/PdfThumbnailProvider.vcxproj`
- New GUID: `{22b3c4d5-e6f7-4081-9a12-3456789abcde}`
- `ConfigurationType`: `Application`, `SubSystem`: `Windows`, `TargetName`: `PowerToys.PdfThumbnailProvider`
- `OutDir`: `$(RepoRoot)$(Platform)\$(Configuration)\`
- Parses CLI `"<inputPdfPath>" <cx>` (clamps `cx` to `[16, 4096]`).
- Renders page 0 via `PdfRenderEngine` fitted within `cx × cx` preserving aspect ratio, opaque white background (`A = 255`), writes `<dir>\<stem>.bmp` via `WriteBmp32`, exits `0` on success / `1` on error.

### 5. `src/modules/previewpane/PdfHandlers.UnitTests/PdfHandlers.UnitTests.vcxproj`
- New GUID: `{33c4d5e6-f708-4192-ab23-456789abcdef}`
- `NativeUnitTestProject`, `OutDir`: `$(RepoRoot)$(Platform)\$(Configuration)\tests\PdfHandlers\`, `TargetName`: `PdfHandlers.UnitTests`.
- Tests:
  - Programmatically generate a valid minimal 1-page PDF (MediaBox `[0 0 200 100]`, content stream `1 0 0 rg 0 0 200 100 re f`) in temp dir, open via `PdfRenderEngine`, assert `pageCount == 1`, render at `cx = 128`, assert `width == 128`, `height == 64`, center pixel is red (`R > 200, G < 50, B < 50, A == 255`).
  - `WriteBmp32` + `LoadImageW(..., LR_LOADFROMFILE | LR_CREATEDIBSECTION)` round-trip verification (dimensions, 32-bit DIB, red pixel intact).
  - Corrupt / empty / missing PDF returns clean failure without throwing/crashing.
  - `ComputeFittedSize` edge cases (square, landscape, portrait, clamping).
  - `ParsePreviewCliArgs` (embedded 64-bit hex `HWND` + rect, standalone omitted args, quoted path with spaces).

## Verification (Worker)
Compile ONLY your 5 assigned `.vcxproj` files:
```powershell
. .\tools\build\build-common.ps1; Ensure-VsDevEnvironment | Out-Null
$opts = '/p:Platform=x64 /p:Configuration=Debug /p:BuildProjectReferences=false /p:SkipLongPathsCheck=true /p:SolutionDir=E:\Depot\TailoredPowerToys\ /m /nologo /clp:Summary;ErrorsOnly;WarningsOnly'
msbuild.exe src\modules\previewpane\powerpreview\powerpreview.vcxproj ($opts -split ' ')
msbuild.exe src\modules\previewpane\FileExplorerDllExporter\FileExplorerDllExporter.vcxproj ($opts -split ' ')
msbuild.exe src\modules\previewpane\PdfHandlers\PdfPreviewHandler.vcxproj ($opts -split ' ')
msbuild.exe src\modules\previewpane\PdfHandlers\PdfThumbnailProvider.vcxproj ($opts -split ' ')
msbuild.exe src\modules\previewpane\PdfHandlers.UnitTests\PdfHandlers.UnitTests.vcxproj ($opts -split ' ')
```
Run `vstest.console.exe` on `x64\Debug\tests\PdfHandlers\PdfHandlers.UnitTests.dll` (100% pass required!).
Report exact created/modified files, build results (0 errors/0 warnings), test counts, outputs verified, and project GUIDs.
