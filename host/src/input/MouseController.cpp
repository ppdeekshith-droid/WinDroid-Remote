#include "MouseController.h"
#include <chrono>
#include <thread>
#include <vector>

namespace windroid {

MouseController::~MouseController() {
    releaseAll();
}

bool MouseController::moveAbsolute(int abs_x, int abs_y) {
    if (simulated_) return true;
    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dx = abs_x;
    input.mi.dy = abs_y;
    input.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
    return SendInput(1, &input, sizeof(INPUT)) == 1;
}

bool MouseController::moveRelative(int dx, int dy) {
    if (dx == 0 && dy == 0) return true;
    if (simulated_) return true;
    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dx = dx;
    input.mi.dy = dy;
    input.mi.dwFlags = MOUSEEVENTF_MOVE;
    return SendInput(1, &input, sizeof(INPUT)) == 1;
}

bool MouseController::buttonDown(std::uint32_t button_flag) {
    std::lock_guard lock(mutex_);
    if (button_flag & ButtonLeft) held_buttons_ |= ButtonLeft;
    if (button_flag & ButtonRight) held_buttons_ |= ButtonRight;
    if (button_flag & ButtonMiddle) held_buttons_ |= ButtonMiddle;
    if (simulated_) return true;

    std::vector<INPUT> inputs;
    if (button_flag & ButtonLeft) {
        INPUT in{}; in.type = INPUT_MOUSE; in.mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
        inputs.push_back(in);
    }
    if (button_flag & ButtonRight) {
        INPUT in{}; in.type = INPUT_MOUSE; in.mi.dwFlags = MOUSEEVENTF_RIGHTDOWN;
        inputs.push_back(in);
    }
    if (button_flag & ButtonMiddle) {
        INPUT in{}; in.type = INPUT_MOUSE; in.mi.dwFlags = MOUSEEVENTF_MIDDLEDOWN;
        inputs.push_back(in);
    }

    if (inputs.empty()) return true;
    return SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT)) == inputs.size();
}

bool MouseController::buttonUp(std::uint32_t button_flag) {
    std::lock_guard lock(mutex_);
    if (button_flag & ButtonLeft) held_buttons_ &= ~ButtonLeft;
    if (button_flag & ButtonRight) held_buttons_ &= ~ButtonRight;
    if (button_flag & ButtonMiddle) held_buttons_ &= ~ButtonMiddle;
    if (simulated_) return true;

    std::vector<INPUT> inputs;
    if (button_flag & ButtonLeft) {
        INPUT in{}; in.type = INPUT_MOUSE; in.mi.dwFlags = MOUSEEVENTF_LEFTUP;
        inputs.push_back(in);
    }
    if (button_flag & ButtonRight) {
        INPUT in{}; in.type = INPUT_MOUSE; in.mi.dwFlags = MOUSEEVENTF_RIGHTUP;
        inputs.push_back(in);
    }
    if (button_flag & ButtonMiddle) {
        INPUT in{}; in.type = INPUT_MOUSE; in.mi.dwFlags = MOUSEEVENTF_MIDDLEUP;
        inputs.push_back(in);
    }

    if (inputs.empty()) return true;
    return SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT)) == inputs.size();
}

bool MouseController::click(std::uint32_t button_flag) {
    bool down = buttonDown(button_flag);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    bool up = buttonUp(button_flag);
    return down && up;
}

bool MouseController::doubleClick(std::uint32_t button_flag) {
    bool c1 = click(button_flag);
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    bool c2 = click(button_flag);
    return c1 && c2;
}

bool MouseController::scroll(double dx, double dy) {
    if (simulated_) return true;
    std::vector<INPUT> inputs;

    if (dy != 0.0) {
        INPUT in{};
        in.type = INPUT_MOUSE;
        in.mi.dwFlags = MOUSEEVENTF_WHEEL;
        in.mi.mouseData = static_cast<DWORD>(static_cast<int>(std::round(dy * WHEEL_DELTA)));
        inputs.push_back(in);
    }
    if (dx != 0.0) {
        INPUT in{};
        in.type = INPUT_MOUSE;
        in.mi.dwFlags = MOUSEEVENTF_HWHEEL;
        in.mi.mouseData = static_cast<DWORD>(static_cast<int>(std::round(dx * WHEEL_DELTA)));
        inputs.push_back(in);
    }

    if (inputs.empty()) return true;
    return SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT)) == inputs.size();
}

void MouseController::releaseAll() {
    std::lock_guard lock(mutex_);
    if (held_buttons_ == 0) return;

    if (simulated_) {
        held_buttons_ = 0;
        return;
    }

    std::vector<INPUT> inputs;
    if (held_buttons_ & ButtonLeft) {
        INPUT in{}; in.type = INPUT_MOUSE; in.mi.dwFlags = MOUSEEVENTF_LEFTUP;
        inputs.push_back(in);
    }
    if (held_buttons_ & ButtonRight) {
        INPUT in{}; in.type = INPUT_MOUSE; in.mi.dwFlags = MOUSEEVENTF_RIGHTUP;
        inputs.push_back(in);
    }
    if (held_buttons_ & ButtonMiddle) {
        INPUT in{}; in.type = INPUT_MOUSE; in.mi.dwFlags = MOUSEEVENTF_MIDDLEUP;
        inputs.push_back(in);
    }

    held_buttons_ = 0;
    if (!inputs.empty()) {
        SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
    }
}

std::uint32_t MouseController::heldButtons() const {
    std::lock_guard lock(mutex_);
    return held_buttons_;
}

} // namespace windroid
