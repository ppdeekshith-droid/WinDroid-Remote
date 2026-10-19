#pragma once

#include <atomic>
#include <cstdint>

namespace windroid {
class StreamStatistics final {
public:
    struct Snapshot {
        std::uint64_t captured{}, submitted{};
        std::uint32_t width{}, height{};
        double conversion_ms{};
    };

    void recordCaptured() noexcept { captured_.fetch_add(1, std::memory_order_relaxed); }
    void recordSubmitted(std::uint32_t width, std::uint32_t height, double conversion_ms) noexcept;
    Snapshot snapshot() const noexcept;
private:
    std::atomic<std::uint64_t> captured_{};
    std::atomic<std::uint64_t> submitted_{};
    std::atomic<std::uint32_t> width_{}, height_{};
    std::atomic<double> conversion_ms_{};
};
} // namespace windroid
