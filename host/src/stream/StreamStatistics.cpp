#include "StreamStatistics.h"

namespace windroid {
void StreamStatistics::recordSubmitted(std::uint32_t width, std::uint32_t height, double conversion_ms) noexcept {
    width_.store(width, std::memory_order_relaxed);
    height_.store(height, std::memory_order_relaxed);
    conversion_ms_.store(conversion_ms, std::memory_order_relaxed);
    submitted_.fetch_add(1, std::memory_order_relaxed);
}

StreamStatistics::Snapshot StreamStatistics::snapshot() const noexcept {
    return {
        captured_.load(std::memory_order_relaxed),
        submitted_.load(std::memory_order_relaxed),
        width_.load(std::memory_order_relaxed),
        height_.load(std::memory_order_relaxed),
        conversion_ms_.load(std::memory_order_relaxed),
    };
}
} // namespace windroid
