#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfmediaengine.h>
#include <oleauto.h>
#include <wrl/client.h>

#include "MediaEngineHost.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>

using Microsoft::WRL::ComPtr;

namespace peek
{
    namespace
    {
        constexpr wchar_t kMediaHostClass[] = L"PowerToys_Peek_MediaHost";
        std::once_flag g_mediaClassOnce;

        LRESULT CALLBACK MediaHostWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
        {
            if (msg == WM_ERASEBKGND)
            {
                HDC hdc = reinterpret_cast<HDC>(wParam);
                RECT rc{};
                GetClientRect(hwnd, &rc);
                FillRect(hdc, &rc, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
                return 1;
            }
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        void EnsureMediaHostClass() noexcept
        {
            std::call_once(g_mediaClassOnce, [] {
                WNDCLASSEXW wc{};
                wc.cbSize = sizeof(wc);
                wc.lpfnWndProc = MediaHostWndProc;
                wc.hInstance = GetModuleHandleW(nullptr);
                wc.lpszClassName = kMediaHostClass;
                wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
                RegisterClassExW(&wc);
            });
        }

        class MediaNotify final : public IMFMediaEngineNotify
        {
        public:
            MediaNotify() = default;

            IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override
            {
                if (!ppv) return E_POINTER;
                if (riid == IID_IUnknown || riid == __uuidof(IMFMediaEngineNotify))
                {
                    *ppv = static_cast<IMFMediaEngineNotify*>(this);
                    AddRef();
                    return S_OK;
                }
                *ppv = nullptr;
                return E_NOINTERFACE;
            }

            IFACEMETHODIMP_(ULONG) AddRef() override
            {
                return static_cast<ULONG>(++m_ref);
            }

            IFACEMETHODIMP_(ULONG) Release() override
            {
                const long r = --m_ref;
                if (r == 0) delete this;
                return static_cast<ULONG>(r);
            }

            IFACEMETHODIMP EventNotify(DWORD evt, DWORD_PTR /*param1*/, DWORD /*param2*/) override
            {
                switch (evt)
                {
                case MF_MEDIA_ENGINE_EVENT_CANPLAY:
                case MF_MEDIA_ENGINE_EVENT_LOADEDMETADATA:
                    m_ready.store(true, std::memory_order_release);
                    break;
                case MF_MEDIA_ENGINE_EVENT_PLAYING:
                    m_playing.store(true, std::memory_order_release);
                    m_ended.store(false, std::memory_order_release);
                    break;
                case MF_MEDIA_ENGINE_EVENT_PAUSE:
                    m_playing.store(false, std::memory_order_release);
                    break;
                case MF_MEDIA_ENGINE_EVENT_ENDED:
                    m_playing.store(false, std::memory_order_release);
                    m_ended.store(true, std::memory_order_release);
                    break;
                case MF_MEDIA_ENGINE_EVENT_ERROR:
                    m_hasError.store(true, std::memory_order_release);
                    m_playing.store(false, std::memory_order_release);
                    break;
                default:
                    break;
                }
                return S_OK;
            }

            void ResetFlags() noexcept
            {
                m_ready.store(false, std::memory_order_release);
                m_playing.store(false, std::memory_order_release);
                m_ended.store(false, std::memory_order_release);
                m_hasError.store(false, std::memory_order_release);
            }

            std::atomic<bool> m_ready{ false };
            std::atomic<bool> m_playing{ false };
            std::atomic<bool> m_ended{ false };
            std::atomic<bool> m_hasError{ false };

        private:
            std::atomic<long> m_ref{ 1 };
        };
    }

    struct MediaEngineHost::Impl
    {
        bool mfStarted = false;
        HWND hwnd = nullptr;
        ComPtr<MediaNotify> notify;
        ComPtr<IMFMediaEngine> engine;
        bool hasMedia = false;
        bool autoPlay = true;
        std::wstring lastError;
    };

    MediaEngineHost::MediaEngineHost()
        : m_impl(std::make_unique<Impl>())
    {
    }

    MediaEngineHost::~MediaEngineHost()
    {
        Shutdown();
    }

    bool MediaEngineHost::Initialize(HWND parentHwnd) noexcept
    {
        if (m_impl->engine && m_impl->hwnd)
        {
            return true;
        }
        EnsureMediaHostClass();
        if (!m_impl->mfStarted)
        {
            if (FAILED(MFStartup(MF_VERSION)))
            {
                m_impl->lastError = L"Media Foundation failed to initialize.";
                return false;
            }
            m_impl->mfStarted = true;
        }

        if (!m_impl->hwnd)
        {
            m_impl->hwnd = CreateWindowExW(
                0,
                kMediaHostClass,
                L"",
                WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                0, 0, 1, 1,
                parentHwnd,
                nullptr,
                GetModuleHandleW(nullptr),
                nullptr);
            if (!m_impl->hwnd)
            {
                m_impl->lastError = L"Failed to create media host window.";
                return false;
            }
        }

        ComPtr<IMFMediaEngineClassFactory> factory;
        if (FAILED(CoCreateInstance(CLSID_MFMediaEngineClassFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) || !factory)
        {
            m_impl->lastError = L"Media Engine factory unavailable.";
            return false;
        }

        ComPtr<IMFAttributes> attrs;
        if (FAILED(MFCreateAttributes(&attrs, 3)) || !attrs)
        {
            return false;
        }

        m_impl->notify.Attach(new MediaNotify());
        attrs->SetUnknown(MF_MEDIA_ENGINE_CALLBACK, m_impl->notify.Get());
        attrs->SetUINT64(MF_MEDIA_ENGINE_PLAYBACK_HWND, reinterpret_cast<UINT64>(m_impl->hwnd));
        attrs->SetUINT32(MF_MEDIA_ENGINE_VIDEO_OUTPUT_FORMAT, DXGI_FORMAT_B8G8R8A8_UNORM);

        const HRESULT hr = factory->CreateInstance(0, attrs.Get(), &m_impl->engine);
        if (FAILED(hr) || !m_impl->engine)
        {
            m_impl->lastError = L"Failed to create Media Engine instance.";
            return false;
        }
        return true;
    }

    void MediaEngineHost::Shutdown() noexcept
    {
        Close();
        if (m_impl->engine)
        {
            m_impl->engine->Shutdown();
            m_impl->engine.Reset();
        }
        m_impl->notify.Reset();
        if (m_impl->hwnd)
        {
            DestroyWindow(m_impl->hwnd);
            m_impl->hwnd = nullptr;
        }
        if (m_impl->mfStarted)
        {
            MFShutdown();
            m_impl->mfStarted = false;
        }
    }

    bool MediaEngineHost::Open(const std::filesystem::path& path, bool autoPlay)
    {
        if (!m_impl->engine)
        {
            return false;
        }
        Close();
        m_impl->autoPlay = autoPlay;
        if (m_impl->notify) m_impl->notify->ResetFlags();
        m_impl->lastError.clear();

        BSTR src = SysAllocString(path.c_str());
        if (!src)
        {
            m_impl->lastError = L"Out of memory allocating media URI.";
            return false;
        }
        const HRESULT hr = m_impl->engine->SetSource(src);
        SysFreeString(src);
        if (FAILED(hr))
        {
            m_impl->lastError = L"Unable to open media file.";
            return false;
        }
        m_impl->engine->SetAutoPlay(autoPlay ? TRUE : FALSE);
        m_impl->engine->Load();
        m_impl->hasMedia = true;
        return true;
    }

    void MediaEngineHost::Close() noexcept
    {
        if (m_impl->engine && m_impl->hasMedia)
        {
            m_impl->engine->Pause();
            m_impl->engine->SetSource(nullptr);
        }
        if (m_impl->notify) m_impl->notify->ResetFlags();
        m_impl->hasMedia = false;
        Show(false);
    }

    void MediaEngineHost::SetBounds(const RECT& rc) noexcept
    {
        if (!m_impl->hwnd) return;
        const int w = std::max(1, static_cast<int>(rc.right - rc.left));
        const int h = std::max(1, static_cast<int>(rc.bottom - rc.top));
        SetWindowPos(m_impl->hwnd, HWND_TOP, rc.left, rc.top, w, h, SWP_NOACTIVATE);
    }

    void MediaEngineHost::Show(bool visible) noexcept
    {
        if (!m_impl->hwnd) return;
        ShowWindow(m_impl->hwnd, visible ? SW_SHOWNOACTIVATE : SW_HIDE);
    }

    void MediaEngineHost::Play() noexcept
    {
        if (m_impl->engine && m_impl->hasMedia)
        {
            m_impl->engine->Play();
        }
    }

    void MediaEngineHost::Pause() noexcept
    {
        if (m_impl->engine && m_impl->hasMedia)
        {
            m_impl->engine->Pause();
        }
    }

    void MediaEngineHost::TogglePlayPause() noexcept
    {
        if (!m_impl->engine || !m_impl->hasMedia) return;
        if (m_impl->engine->IsPaused())
        {
            m_impl->engine->Play();
        }
        else
        {
            m_impl->engine->Pause();
        }
    }

    void MediaEngineHost::Seek(double seconds) noexcept
    {
        if (!m_impl->engine || !m_impl->hasMedia) return;
        const double dur = m_impl->engine->GetDuration();
        if (std::isfinite(dur) && dur > 0.0)
        {
            seconds = std::clamp(seconds, 0.0, dur);
        }
        else
        {
            seconds = std::max(0.0, seconds);
        }
        m_impl->engine->SetCurrentTime(seconds);
    }

    void MediaEngineHost::SetMuted(bool muted) noexcept
    {
        if (m_impl->engine)
        {
            m_impl->engine->SetMuted(muted ? TRUE : FALSE);
        }
    }

    void MediaEngineHost::SetVolume(double volume) noexcept
    {
        if (m_impl->engine)
        {
            m_impl->engine->SetVolume(std::clamp(volume, 0.0, 1.0));
        }
    }

    MediaState MediaEngineHost::GetState() const noexcept
    {
        MediaState s;
        s.hasMedia = m_impl->hasMedia;
        s.error = m_impl->lastError;
        if (!m_impl->engine || !m_impl->hasMedia)
        {
            return s;
        }
        if (m_impl->notify)
        {
            s.ready = m_impl->notify->m_ready.load(std::memory_order_acquire);
            s.ended = m_impl->notify->m_ended.load(std::memory_order_acquire);
            s.hasError = m_impl->notify->m_hasError.load(std::memory_order_acquire);
        }
        s.playing = (m_impl->engine->IsPaused() == FALSE) && !s.ended;
        s.muted = (m_impl->engine->GetMuted() != FALSE);
        s.volume = m_impl->engine->GetVolume();
        const double pos = m_impl->engine->GetCurrentTime();
        const double dur = m_impl->engine->GetDuration();
        s.positionSec = std::isfinite(pos) ? pos : 0.0;
        s.durationSec = (std::isfinite(dur) && dur > 0.0) ? dur : 0.0;
        if (s.hasError && s.error.empty())
        {
            s.error = L"Unable to decode this media file.";
        }
        return s;
    }

    HWND MediaEngineHost::GetHwnd() const noexcept
    {
        return m_impl->hwnd;
    }
}
