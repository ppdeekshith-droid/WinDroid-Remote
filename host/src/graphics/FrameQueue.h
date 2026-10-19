#pragma once
#include "CapturedFrame.h"
#include <deque>
#include <mutex>

namespace windroid {
class FrameQueue final {
public:
    static constexpr std::size_t capacity = 2;
    void push(FramePtr frame) {
        std::lock_guard lock(mutex_);
        if (frames_.size() == capacity) frames_.pop_front();
        frames_.push_back(std::move(frame));
    }
    FramePtr latest() const {
        std::lock_guard lock(mutex_);
        return frames_.empty() ? nullptr : frames_.back();
    }
    std::size_t size() const { std::lock_guard lock(mutex_); return frames_.size(); }
    FramePtr pop() {
        std::lock_guard lock(mutex_);
        if (frames_.empty()) return {};
        auto frame = std::move(frames_.front()); frames_.pop_front(); return frame;
    }
    void discardOldest() { (void)pop(); }
    void clear() { std::lock_guard lock(mutex_); frames_.clear(); }
private:
    mutable std::mutex mutex_;
    std::deque<FramePtr> frames_;
};
} // namespace windroid
