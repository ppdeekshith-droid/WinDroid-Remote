#pragma once
#include "../graphics/FrameMetrics.h"
#include "../graphics/CapturedFrame.h"
namespace windroid {
class IScreenCapture {
public:
    virtual ~IScreenCapture() = default;
    virtual HRESULT start(HMONITOR monitor) noexcept = 0;
    virtual HRESULT startWindow(HWND window) noexcept = 0;
    virtual void stop() noexcept = 0;
    virtual FramePtr latest() const = 0; // Non-consuming newest frame.
    virtual FramePtr pop() = 0; // Consuming oldest queued frame.
    virtual FrameMetrics stats() const = 0;
};
} // namespace windroid
