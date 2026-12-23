#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <filesystem>
#include <memory>
#include <string>

namespace peek
{
    class ShellPreviewHost
    {
    public:
        ShellPreviewHost();
        ~ShellPreviewHost();

        ShellPreviewHost(const ShellPreviewHost&) = delete;
        ShellPreviewHost& operator=(const ShellPreviewHost&) = delete;

        bool Initialize(HWND parentHwnd) noexcept;
        void Shutdown() noexcept;

        bool TryOpen(const std::filesystem::path& path, const RECT& rc);
        void Unload() noexcept;

        void SetBounds(const RECT& rc) noexcept;
        void Show(bool visible) noexcept;

        bool IsActive() const noexcept;
        std::wstring HandlerClsid() const;

    private:
        struct Impl;
        std::unique_ptr<Impl> m_impl;
    };
}
