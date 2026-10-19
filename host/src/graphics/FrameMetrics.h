#pragma once
#include <cstdint>
#include <string>
#include <windows.h>

namespace windroid {
enum class CaptureStatus { Stopped, Running, Closed, Error, DeviceLost };
struct FrameMetrics {
    CaptureStatus status{CaptureStatus::Stopped};
    HRESULT error{S_OK};
    std::uint64_t received{}, published{}, dropped{}, resizes{};
    std::uint64_t replaced{}, deviceErrors{};
    std::uint32_t queueDepth{}, queueHighWater{};
    double processingMs{}; // Most recent FrameArrived callback duration.
    std::wstring adapterDescription;
    std::uint32_t width{}, height{};
};
} // namespace windroid
