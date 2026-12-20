# Spec: Native C++ SVG & Markdown File Explorer Handlers (`T3.2`)

## Scope & Constraints
- **Allowed directories:**
  - `src/modules/previewpane/SvgHandlers/`
  - `src/modules/previewpane/MarkdownPreviewHandler/`
  - `src/modules/previewpane/SvgMarkdown.UnitTests/`
- **Do NOT modify:** `PowerToys.slnx`, `TASKBOARD.md`, `docs/`, `src/common/`, `src/runner/`, `powerpreview/`, `FileExplorerDllExporter/`, `PdfHandlers/`, `PdfHandlers.UnitTests/`, or other modules.
- **Target OS & Arch:** Windows 11 only (`10.0.22000.0` min, `10.0.26100.0` SDK), `x64` and `ARM64` only. No `Win32` configs, no Win10 shims, no x86/x64-only intrinsics/asm, clean 64-bit casts (`uintptr_t`/`INT_PTR`/`LONG_PTR`).
- **Pure native C++23 (`stdcpplatest`, `/W4 /WX`).** Zero C#, zero .NET, zero WebView2, zero new third-party dependencies.

## Projects & GUIDs

### 1. `src/modules/previewpane/SvgHandlers/SvgPreviewHandler.vcxproj`
- New GUID: `{44d5e6f7-0819-42a3-bc34-56789abcdef0}`
- `ConfigurationType`: `Application`, `SubSystem`: `Windows`, `TargetName`: `PowerToys.SvgPreviewHandler`
- `OutDir`: `$(RepoRoot)$(Platform)\$(Configuration)\`
- References: `logger.vcxproj` (`{d9b8fc84-322a-4f9f-bbb9-20915c47ddfd}`), `SettingsAPI.vcxproj` (`{6955446d-23f7-4023-9bb3-8657f904af99}`), `Themes.vcxproj` (`{98537082-0fdb-40de-abd8-0dc5a4269bab}`), `Display.vcxproj` (`{caba8dfb-823b-4bf2-93ac-3f31984150d9}`).
- Imports: `deps\spdlog.props`, `packages\Microsoft.Windows.CppWinRT.2.0.250303.1`, `packages\Microsoft.Windows.ImplementationLibrary.1.0.260126.7`.
- Link: `d2d1.lib;d3d11.lib;dxgi.lib;shlwapi.lib;shcore.lib;shell32.lib;user32.lib;gdi32.lib;ole32.lib;uxtheme.lib;advapi32.lib`.
- **Shared SVG & Settings Engine (`SvgRenderEngine.h`/`.cpp`, `SvgSettings.h`/`.cpp`, `SvgBmpWriter.h`/`.cpp`, `PrecompiledHeader=NotUsing`):**
  - Renders SVG natively via Windows 11 in-box **Direct2D 1.3 `ID2D1DeviceContext5::CreateSvgDocument`**:
    - Creates D3D11 device with `D3D11_CREATE_DEVICE_BGRA_SUPPORT` (Hardware first, WARP fallback!).
    - Creates `ID2D1Factory6` → `ID2D1Device5` → `ID2D1DeviceContext5`.
    - Creates `IStream` over UTF-8 SVG bytes (`SHCreateMemStream`).
    - Calls `CreateSvgDocument(stream, viewportSize, &svgDoc)` and determines natural size from `viewBox` attribute or root `width`/`height` attributes (sensible fallback `512x512` if neither is present). Reject empty / non-SVG / malformed XML cleanly!
    - Note: `DrawSvgDocument` renders cleanly preserving transparency on `DXGI_FORMAT_B8G8R8A8_UNORM` / `D2D1_ALPHA_MODE_PREMULTIPLIED` target bitmap.
    - Offscreen `RenderSvgToBgra(svgBytes, maxDim, outWidth, outHeight, outBgraPixels)`: computes aspect-ratio-preserving fitted dimensions within `maxDim × maxDim` (clamped `[16, 4096]`), renders to `ID2D1Bitmap1` (`D2D1_BITMAP_OPTIONS_TARGET`), copies to CPU staging `ID2D1Bitmap1` (`CPU_READ | CANNOT_DRAW`), maps and un-premultiplies or preserves BGRA cleanly (`WTSAT_ARGB` expects premultiplied or standard ARGB; check `A == 0` outside shape and correct RGB inside solid shapes!).
  - `SvgSettings` (pure C++ JSON reader for `%LOCALAPPDATA%\Microsoft\PowerToys\File Explorer\settings.json`):
    - `svg-previewer-background-color-mode`: `0 = Default` (Win11 dark/light theme background), `1 = Solid`, `2 = Checkered`.
    - `svg-previewer-background-solid-color`: `#RRGGBB` hex string (default `#FFFFFF`).
    - `svg-previewer-background-checkered-shade`: `0 = Light`, `1 = Dark`.
    - Accepts both bare values and `{"value": ...}` wrapper objects cleanly.
  - `WriteSvgBmp32(path, width, height, bgraPixels, stride)`: classic 40-byte `BITMAPINFOHEADER` 32-bit bottom-up BGRA BMP (`biCompression = BI_RGB`).
- **Preview Viewer (`PowerToys.SvgPreviewHandler.exe`):**
  - Parses CLI `"<filePath>" [<hwndParentHex> <left> <right> <top> <bottom>]` (64-bit `uintptr_t` hex `HWND`, supports standalone mode when omitted or `0`).
  - Embedded mode: `WS_CHILD | WS_VISIBLE` inside `m_hwndParent`, listens on `CommonSharedConstants::SVG_PREVIEW_RESIZE_EVENT`, exits cleanly if `!IsWindow(m_hwndParent)`.
  - Standalone mode: `WS_OVERLAPPEDWINDOW`.
  - Background follows `SvgSettings` (`Default` theme solid, `Solid` color, or `Checkered` light/dark checkerboard).
  - Aspect-ratio-preserving fit, `Ctrl+Wheel` zoom, left-drag pan, double-click resets zoom/pan.

### 2. `src/modules/previewpane/SvgHandlers/SvgThumbnailProvider.vcxproj`
- New GUID: `{55e6f708-192a-43b4-cd45-6789abcdef01}`
- `ConfigurationType`: `Application`, `SubSystem`: `Windows`, `TargetName`: `PowerToys.SvgThumbnailProvider`
- `OutDir`: `$(RepoRoot)$(Platform)\$(Configuration)\`
- Parses CLI `"<inputSvgPath>" <cx>` (clamps `cx` to `[16, 4096]`).
- Renders SVG via `SvgRenderEngine` preserving alpha transparency (`A == 0` outside shape), writes `<dir>\<stem>.bmp` via `WriteSvgBmp32`, exits `0` on success / `1` on error.

### 3. `src/modules/previewpane/MarkdownPreviewHandler/MarkdownPreviewHandler.vcxproj`
- New GUID: `{66f70819-2a3b-44c5-de56-789abcdef012}`
- `ConfigurationType`: `Application`, `SubSystem`: `Windows`, `TargetName`: `PowerToys.MarkdownPreviewHandler`
- `OutDir`: `$(RepoRoot)$(Platform)\$(Configuration)\`
- References: `logger.vcxproj`, `SettingsAPI.vcxproj`, `Themes.vcxproj`, `Display.vcxproj`.
- Imports: `deps\spdlog.props`, `packages\Microsoft.Windows.CppWinRT.2.0.250303.1`, `packages\Microsoft.Windows.ImplementationLibrary.1.0.260126.7`.
- Link: `d2d1.lib;dwrite.lib;shlwapi.lib;shcore.lib;shell32.lib;user32.lib;gdi32.lib;ole32.lib;uxtheme.lib;advapi32.lib`.
- **Pure C++23 `MarkdownParser` (`MarkdownParser.h`/`.cpp`, `PrecompiledHeader=NotUsing`):**
  - Strips UTF-8 BOM, normalizes CRLF/CR/LF.
  - Block elements:
    - ATX headings (`#`–`######`) and setext headings (`===` / `---`)
    - Paragraphs
    - Fenced code blocks (`` ``` `` / `~~~` with optional language label) and 4-space indented code blocks
    - Blockquotes (`>`)
    - Unordered lists (`-`, `*`, `+`), ordered lists (`1.`), GFM task lists (`- [ ]` / `- [x]`)
    - Horizontal rules (`---`, `***`, `___`)
    - GFM pipe tables (`| ... |` + alignment separator row `:---`, `:---:`, `---:`)
  - Inline spans:
    - `**bold**` / `__bold__`, `*italic*` / `_italic_`, `~~strikethrough~~`, `` `inline code` ``, `[label](url)`, `![alt](src)`, backslash escapes.
- **Direct2D + DirectWrite Scrollable Viewer (`PowerToys.MarkdownPreviewHandler.exe`):**
  - Parses CLI `"<filePath>" [<hwndParentHex> <left> <right> <top> <bottom>]` (supports standalone mode when omitted or `0`).
  - Synced with Windows 11 dark/light theme (`WindowsColors::is_dark_mode()`).
  - Clean Segoe UI + Consolas typography, tinted code block cards with subtle language tag, blockquote left accent bars, crisp table gridlines/header tint, styled link color, task checkboxes.
  - Dynamic reflow on `CommonSharedConstants::MARKDOWN_PREVIEW_RESIZE_EVENT` and `WM_SIZE`, smooth scrolling (`WM_MOUSEWHEEL`, `WM_VSCROLL`, `Up`/`Down`/`PageUp`/`PageDown`/`Home`/`End`), auto-exit when `!IsWindow(m_hwndParent)`.

### 4. `src/modules/previewpane/SvgMarkdown.UnitTests/SvgMarkdown.UnitTests.vcxproj`
- New GUID: `{7708192a-3b4c-45d6-ef67-89abcdef0123}`
- `NativeUnitTestProject`, `OutDir`: `$(RepoRoot)$(Platform)\$(Configuration)\tests\SvgMarkdown\`, `TargetName`: `SvgMarkdown.UnitTests`.
- Tests:
  - SVG: red square SVG (`#ff0000`) renders non-zero red opaque pixels; transparent-background non-square SVG (`viewBox="0 0 200 100"`) preserves 2:1 aspect ratio and `A == 0` outside the shape; `WriteSvgBmp32` + `LoadImageW(..., LR_LOADFROMFILE | LR_CREATEDIBSECTION)` round-trip; empty/malformed/non-SVG returns clean error; `SvgSettings` parses `Default`/`Solid`/`Checkered` modes (bare & wrapped `{"value":...}`) and `#RRGGBB` hex colors.
  - Markdown: ATX H1–H6, setext H1/H2, bold/italic/strikethrough/inline code, fenced code blocks with language, indented code blocks, blockquotes, unordered/ordered/task lists, GFM tables with alignment, horizontal rules, links/images, backslash escapes, UTF-8 BOM + CRLF normalization, empty/malformed inputs.

## Verification (Worker)
Compile ONLY your 4 assigned `.vcxproj` files:
```powershell
. .\tools\build\build-common.ps1; Ensure-VsDevEnvironment | Out-Null
$opts = '/p:Platform=x64 /p:Configuration=Debug /p:BuildProjectReferences=false /p:SkipLongPathsCheck=true /p:SolutionDir=E:\Depot\TailoredPowerToys\ /m /nologo /clp:Summary;ErrorsOnly;WarningsOnly'
msbuild.exe src\modules\previewpane\SvgHandlers\SvgPreviewHandler.vcxproj ($opts -split ' ')
msbuild.exe src\modules\previewpane\SvgHandlers\SvgThumbnailProvider.vcxproj ($opts -split ' ')
msbuild.exe src\modules\previewpane\MarkdownPreviewHandler\MarkdownPreviewHandler.vcxproj ($opts -split ' ')
msbuild.exe src\modules\previewpane\SvgMarkdown.UnitTests\SvgMarkdown.UnitTests.vcxproj ($opts -split ' ')
```
Run `vstest.console.exe` on `x64\Debug\tests\SvgMarkdown\SvgMarkdown.UnitTests.dll` (100% pass required!).
Report exact created files, build results (0 errors/0 warnings), test counts, outputs verified, and project GUIDs.
