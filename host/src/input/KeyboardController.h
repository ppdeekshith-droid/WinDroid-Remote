#pragma once

#include <windows.h>
#include <mutex>
#include <set>
#include <string>

namespace windroid {

class KeyboardController {
public:
    KeyboardController() = default;
    ~KeyboardController();

    void setSimulated(bool simulated) noexcept { simulated_ = simulated; }
    bool isSimulated() const noexcept { return simulated_; }

    bool keyDown(int vk_code, int modifiers = 0);
    bool keyUp(int vk_code, int modifiers = 0);
    bool keyPress(int vk_code, int modifiers = 0);
    bool sendText(const std::string& utf8_text);

    // Releases all currently held keys immediately
    void releaseAll();

    std::set<int> heldKeys() const;

private:
    static bool isExtendedKey(int vk) noexcept;

    mutable std::mutex mutex_;
    std::set<int> held_keys_;
    bool simulated_{false};
};

} // namespace windroid
