#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <d3d11.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>

namespace windroid {
class D3D11Device;
// Shared across capture generations: retained frames cannot cause unbounded allocation.
struct FrameBudget { std::atomic<unsigned> held{0}; };
// Treat texture as read-only. Keep this entire lease alive until consumer GPU work
// completes (an AddRef on texture alone does not prevent framepool reuse).
struct CapturedFrame final {
    winrt::com_ptr<ID3D11Texture2D> texture;
    std::shared_ptr<D3D11Device> device;
    std::shared_ptr<void> poolOwner; // Defers pool Close until all acquired frames return.
    std::uint32_t width{}, height{};
    std::int64_t timestamp100ns{};
    std::uint64_t sequence{};
    CapturedFrame(winrt::Windows::Graphics::Capture::Direct3D11CaptureFrame frame,
                  std::shared_ptr<FrameBudget> budget) : frame_(std::move(frame)), budget_(std::move(budget)) {
        ++budget_->held;
    }
    ~CapturedFrame() noexcept {
        try { if (frame_) frame_.Close(); } catch (...) {}
        frame_ = nullptr;
        texture = nullptr;
        poolOwner.reset();
        --budget_->held;
    }
    CapturedFrame(const CapturedFrame&) = delete;
    CapturedFrame& operator=(const CapturedFrame&) = delete;
private:
    winrt::Windows::Graphics::Capture::Direct3D11CaptureFrame frame_{nullptr};
    std::shared_ptr<FrameBudget> budget_;
};
using FramePtr = std::shared_ptr<const CapturedFrame>;
} // namespace windroid
