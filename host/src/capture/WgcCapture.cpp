#include "WgcCapture.h"
#include "../graphics/D3D11Device.h"
#include "../graphics/FrameQueue.h"
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <algorithm>
#include <chrono>
#include <roapi.h>
#pragma comment(lib, "runtimeobject.lib")

namespace windroid {
using namespace winrt::Windows::Graphics::Capture;
using winrt::Windows::Graphics::SizeInt32;
namespace {
struct Apartment {
    HRESULT result{RoInitialize(RO_INIT_MULTITHREADED)};
    Apartment() { if (result != RPC_E_CHANGED_MODE) winrt::check_hresult(result); }
    ~Apartment() { if (SUCCEEDED(result)) RoUninitialize(); }
};
struct PoolOwner {
    Direct3D11CaptureFramePool pool{nullptr};
    ~PoolOwner() noexcept { try { if (pool) pool.Close(); } catch (...) {} }
};
}
struct WgcCapture::State {
    std::mutex mutex;
    FrameQueue queue;
    FrameMetrics metrics;
    bool stopping{};
    std::shared_ptr<FrameBudget> budget;
    std::shared_ptr<D3D11Device> device;
    GraphicsCaptureItem item{nullptr};
    Direct3D11CaptureFramePool pool{nullptr};
    std::shared_ptr<PoolOwner> poolOwner;
    GraphicsCaptureSession session{nullptr};
    winrt::event_token arrived{}, closed{};
    bool arrivedRegistered{}, closedRegistered{};
    SizeInt32 size{};

    void fail(HRESULT hr) noexcept {
        metrics.error = hr;
        const HRESULT removed = device ? device->removedReason() : S_OK;
        metrics.status = FAILED(removed) || hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET
            ? CaptureStatus::DeviceLost : CaptureStatus::Error;
        if (FAILED(removed)) metrics.error = removed;
        if (metrics.status == CaptureStatus::DeviceLost) ++metrics.deviceErrors;
    }
    void onFrame(const Direct3D11CaptureFramePool& sender) noexcept {
        std::lock_guard lock(mutex);
        if (stopping || metrics.status != CaptureStatus::Running) return;
        ++metrics.received; // FrameArrived callbacks, including empty drains.
        struct Timing {
            FrameMetrics& metrics;
            std::chrono::steady_clock::time_point begin{std::chrono::steady_clock::now()};
            ~Timing() { metrics.processingMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count(); }
        } timing{metrics};
        try {
            winrt::check_hresult(device->removedReason());
            auto frame = sender.TryGetNextFrame();
            if (!frame) return;
            const auto content = frame.ContentSize();
            if (content.Width <= 0 || content.Height <= 0) {
                ++metrics.dropped; frame.Close(); return;
            }
            if (content.Width != size.Width || content.Height != size.Height) {
                // All leases must be returned before Recreate: old consumers may be
                // reading GPU resources. Drop this transition frame and retry later.
                frame.Close(); queue.clear(); ++metrics.dropped;
                if (budget->held.load() != 0) return;
                sender.Recreate(device->winrtDevice(),
                    winrt::Windows::Graphics::DirectX::DirectXPixelFormat::B8G8R8A8UIntNormalized,
                    3, content);
                size = content; ++metrics.resizes;
                metrics.width = content.Width; metrics.height = content.Height;
                return;
            }
            // Evict queued ownership before admitting another lease. If a consumer
            // pins both leases, skip capture rather than allocating more resources.
            if (budget->held.load() >= 2 && queue.size() != 0) { queue.discardOldest(); ++metrics.replaced; }
            if (budget->held.load() >= 2) {
                ++metrics.dropped; frame.Close(); return;
            }
            auto lease = std::make_shared<CapturedFrame>(frame, budget);
            lease->poolOwner = poolOwner;
            auto access = frame.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
            winrt::check_hresult(access->GetInterface(__uuidof(ID3D11Texture2D), lease->texture.put_void()));
            D3D11_TEXTURE2D_DESC desc{}; lease->texture->GetDesc(&desc);
            lease->width = (std::min)(static_cast<UINT>(content.Width), desc.Width);
            lease->height = (std::min)(static_cast<UINT>(content.Height), desc.Height);
            lease->timestamp100ns = frame.SystemRelativeTime().count();
            lease->sequence = metrics.received; lease->device = device;
            queue.push(std::move(lease)); ++metrics.published;
            metrics.queueHighWater = (std::max)(metrics.queueHighWater, static_cast<std::uint32_t>(queue.size()));
        } catch (...) { fail(winrt::to_hresult()); }
    }
};

WgcCapture::WgcCapture() : state_(std::make_shared<State>()), budget_(std::make_shared<FrameBudget>()) {}
WgcCapture::~WgcCapture() { stop(); }
HRESULT WgcCapture::start(HMONITOR monitor) noexcept {
    if (!monitor) return E_INVALIDARG;
    return startTarget(monitor, nullptr);
}
HRESULT WgcCapture::startWindow(HWND window) noexcept {
    if (!window || !IsWindow(window)) return E_INVALIDARG;
    return startTarget(nullptr, window);
}
HRESULT WgcCapture::startTarget(HMONITOR monitor, HWND window) noexcept {
    std::lock_guard control(lifecycle_);
    stopLocked();
    try {
        Apartment apartment;
        state_ = std::make_shared<State>();
        auto s = state_; s->budget = budget_;
        if (!GraphicsCaptureSession::IsSupported()) winrt::throw_hresult(E_NOTIMPL);
        // At most one active device/pool plus two retained old frames. Refuse a
        // restart until old leases drain, bounding even repeated device-loss retries.
        if (budget_->held.load() != 0) winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_BUSY));
        s->device = D3D11Device::create();
        s->metrics.adapterDescription = s->device->adapterDescription();
        auto interop = winrt::get_activation_factory<GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
        if (!monitor && !window) {
            monitor = MonitorFromWindow(nullptr, MONITOR_DEFAULTTOPRIMARY);
        }
        if (monitor) winrt::check_hresult(interop->CreateForMonitor(monitor,
            winrt::guid_of<GraphicsCaptureItem>(), winrt::put_abi(s->item)));
        else winrt::check_hresult(interop->CreateForWindow(window,
            winrt::guid_of<GraphicsCaptureItem>(), winrt::put_abi(s->item)));
        s->size = s->item.Size();
        if (s->size.Width <= 0 || s->size.Height <= 0) winrt::throw_hresult(E_INVALIDARG);
        s->pool = Direct3D11CaptureFramePool::CreateFreeThreaded(s->device->winrtDevice(),
            winrt::Windows::Graphics::DirectX::DirectXPixelFormat::B8G8R8A8UIntNormalized, 3, s->size);
        s->poolOwner = std::make_shared<PoolOwner>();
        s->poolOwner->pool = s->pool;
        s->session = s->pool.CreateCaptureSession(s->item);
        std::weak_ptr<State> weak = s;
        s->arrived = s->pool.FrameArrived([weak](auto const& sender, auto const&) {
            if (auto state = weak.lock()) state->onFrame(sender);
        });
        s->arrivedRegistered = true;
        s->closed = s->item.Closed([weak](auto const&, auto const&) {
            if (auto state = weak.lock()) {
                std::lock_guard lock(state->mutex);
                if (!state->stopping) { state->metrics.status = CaptureStatus::Closed; state->queue.clear(); }
            }
        });
        s->closedRegistered = true;
        {
            std::lock_guard lock(s->mutex);
            s->metrics.status = CaptureStatus::Running;
            s->metrics.width = s->size.Width; s->metrics.height = s->size.Height;
        }
        s->session.StartCapture();
        return S_OK;
    } catch (...) {
        const HRESULT error = winrt::to_hresult();
        stopLocked();
        std::lock_guard lock(state_->mutex); state_->fail(error);
        return error;
    }
}
void WgcCapture::stopLocked() noexcept {
    auto s = state_;
    {
        std::lock_guard lock(s->mutex);
        s->stopping = true;
    }
    // Never revoke/close under mutex: WGC can wait for an in-flight callback.
    try { if (s->arrivedRegistered) s->pool.FrameArrived(s->arrived); } catch (...) {}
    try { if (s->closedRegistered) s->item.Closed(s->closed); } catch (...) {}
    s->arrivedRegistered = s->closedRegistered = false;
    try { if (s->session) s->session.Close(); } catch (...) {}
    s->queue.clear();
    s->pool = nullptr;
    s->poolOwner.reset(); // Last outstanding lease closes the pool, if any.
    {
        std::lock_guard lock(s->mutex);
        s->session = nullptr; s->pool = nullptr; s->item = nullptr; s->device.reset();
        s->metrics.status = CaptureStatus::Stopped;
    }
}
void WgcCapture::stop() noexcept { std::lock_guard control(lifecycle_); stopLocked(); }
FramePtr WgcCapture::latest() const { std::lock_guard control(lifecycle_); return state_->queue.latest(); }
FramePtr WgcCapture::pop() { std::lock_guard control(lifecycle_); return state_->queue.pop(); }
FrameMetrics WgcCapture::stats() const {
    std::lock_guard control(lifecycle_);
    std::lock_guard lock(state_->mutex);
    if (state_->metrics.status == CaptureStatus::Running && state_->device) {
        const auto hr = state_->device->removedReason();
        if (FAILED(hr)) state_->fail(hr);
    }
    auto result = state_->metrics;
    result.queueDepth = static_cast<std::uint32_t>(state_->queue.size());
    return result;
}
} // namespace windroid
