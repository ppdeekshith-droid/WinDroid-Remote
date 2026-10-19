#pragma once
#include "IScreenCapture.h"
#include <mutex>
namespace windroid {
// Control calls initialize a temporary MTA if the calling thread has no apartment.
// Free-threaded callbacks need no UI dispatcher. Concurrent public calls are safe.
// Recover Closed/Error/DeviceLost by stop(), re-enumeration, and start(valid target).
// Stop never waits while holding a callback lock. Outstanding frame leases survive it.
class WgcCapture final : public IScreenCapture {
public:
    WgcCapture();
    ~WgcCapture() override;
    HRESULT start(HMONITOR monitor) noexcept override;
    HRESULT startWindow(HWND window) noexcept override;
    void stop() noexcept override;
    FramePtr latest() const override;
    FramePtr pop() override;
    FrameMetrics stats() const override;
private:
    struct State;
    HRESULT startTarget(HMONITOR monitor, HWND window) noexcept;
    void stopLocked() noexcept;
    mutable std::mutex lifecycle_;
    std::shared_ptr<State> state_;
    std::shared_ptr<FrameBudget> budget_;
};
} // namespace windroid
