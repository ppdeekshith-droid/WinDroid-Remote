#pragma once

#include "protocol.h"
#include <windows.h>
#include <cstdint>
#include <mutex>

namespace windroid {

class MouseController {
public:
    enum ButtonFlag : std::uint32_t {
        ButtonLeft = 1 << 0,
        ButtonRight = 1 << 1,
        ButtonMiddle = 1 << 2
    };

    MouseController() = default;
    ~MouseController();

    void setSimulated(bool simulated) noexcept { simulated_ = simulated; }
    bool isSimulated() const noexcept { return simulated_; }

    bool moveAbsolute(int abs_x, int abs_y);
    bool moveRelative(int dx, int dy);
    bool buttonDown(std::uint32_t button_flag);
    bool buttonUp(std::uint32_t button_flag);
    bool click(std::uint32_t button_flag);
    bool doubleClick(std::uint32_t button_flag);
    bool scroll(double dx, double dy);

    // Releases all currently held mouse buttons immediately
    void releaseAll();

    std::uint32_t heldButtons() const;

private:
    mutable std::mutex mutex_;
    std::uint32_t held_buttons_{0};
    bool simulated_{false};
};

} // namespace windroid
