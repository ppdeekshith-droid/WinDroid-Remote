#include "capture/WgcCapture.h"
#include "graphics/FrameQueue.h"
#include <atomic>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
// Metadata-only fixtures exercise queue ownership, never pretend to be captured frames.
windroid::FramePtr fixture(std::uint64_t sequence,
                          const std::shared_ptr<windroid::FrameBudget>& budget) {
    auto frame = std::make_shared<windroid::CapturedFrame>(nullptr, budget);
    frame->sequence = sequence;
    return frame;
}
void queueContract() {
    using namespace windroid;
    FrameQueue queue;
    auto budget = std::make_shared<FrameBudget>();
    check(FrameQueue::capacity == 2, "queue capacity must be two");
    check(!queue.latest() && !queue.pop(), "empty queue must return null");
    queue.push(fixture(1, budget));
    queue.push(fixture(2, budget));
    queue.push(fixture(3, budget));
    check(budget->held == 2, "overflow must release oldest queued lease");
    check(queue.latest()->sequence == 3, "latest must be newest");
    check(queue.latest()->sequence == 3, "latest must not consume");
    auto retained = queue.pop();
    check(retained && retained->sequence == 2, "pop must return oldest surviving frame");
    queue.clear();
    check(!queue.latest() && !queue.pop(), "clear must empty queue");
    check(budget->held == 1 && retained->sequence == 2, "consumer lease must survive clear");
    retained.reset();
    check(budget->held == 0, "all leases must be released");
    queue.push(fixture(4, budget));
    queue.discardOldest();
    queue.discardOldest();
    check(!queue.pop() && budget->held == 0, "discard must tolerate empty queue");
    std::cout << "PASS queue_contract (metadata-only fixtures)\n";
}
void queueStress() {
    using namespace windroid;
    FrameQueue queue;
    auto budget = std::make_shared<FrameBudget>();
    constexpr std::uint64_t count = 100000;
    std::atomic<bool> done{false}, badOrder{false};
    std::atomic<std::uint64_t> consumed{0};
    std::thread consumer([&] {
        std::uint64_t last = 0;
        for (;;) {
            auto frame = queue.pop();
            if (frame) {
                if (frame->sequence <= last) badOrder = true;
                last = frame->sequence;
                ++consumed;
            } else if (done.load()) {
                // Producer has completed; drain any publication racing the empty read.
                frame = queue.pop();
                if (!frame) break;
                if (frame->sequence <= last) badOrder = true;
                last = frame->sequence;
                ++consumed;
            } else std::this_thread::yield();
        }
    });
    for (std::uint64_t i = 1; i <= count; ++i) queue.push(fixture(i, budget));
    done = true;
    consumer.join();
    check(!badOrder, "concurrent queue must preserve surviving sequence order");
    check(consumed > 0 && consumed <= count, "invalid consumed count");
    queue.clear();
    check(budget->held == 0, "stress leaked frame leases");
    for (std::uint64_t i = 1; i <= count; ++i) {
        queue.push(fixture(i, budget));
        check(budget->held <= FrameQueue::capacity, "slow-consumer queue exceeded bound");
    }
    check(queue.pop()->sequence == count - 1, "stress eviction lost penultimate frame");
    check(queue.pop()->sequence == count, "stress eviction lost newest frame");
    check(!queue.pop() && budget->held == 0, "stress drain failed");
    std::cout << "PASS queue_stress produced=" << count << " consumed=" << consumed
              << " slow_consumer_capacity=" << FrameQueue::capacity << '\n';
}
void invalidHandles() {
    windroid::WgcCapture capture;
    check(capture.stats().status == windroid::CaptureStatus::Stopped, "initial state not stopped");
    check(FAILED(capture.start(nullptr)), "null monitor must fail");
    check(FAILED(capture.start(reinterpret_cast<HMONITOR>(static_cast<INT_PTR>(-1)))), "invalid monitor must fail");
    check(FAILED(capture.startWindow(nullptr)), "null window must fail");
    check(FAILED(capture.startWindow(reinterpret_cast<HWND>(static_cast<INT_PTR>(-1)))), "invalid window must fail");
    check(!capture.latest() && !capture.pop(), "invalid target published a frame");
    capture.stop();
    capture.stop();
    check(capture.stats().status == windroid::CaptureStatus::Stopped, "stop must be idempotent");
    std::cout << "PASS invalid_handles_and_idempotent_stop\n";
}
}
int main() {
    try {
        queueContract();
        queueStress();
        invalidHandles();
        std::cout << "SKIP simulated_availability_failure: backend exposes no injection hook\n"
                     "SKIP simulated_device_loss_policy: backend exposes no injection hook\n"
                     "SKIP simulated_resize_policy: backend exposes no injection hook\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL capture_tests: " << e.what() << '\n';
    } catch (...) {
        std::cerr << "FAIL capture_tests: unknown exception\n";
    }
    return 1;
}
