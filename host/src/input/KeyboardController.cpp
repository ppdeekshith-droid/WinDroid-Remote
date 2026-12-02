#include "KeyboardController.h"
#include <chrono>
#include <thread>
#include <vector>

namespace windroid {

KeyboardController::~KeyboardController() {
    releaseAll();
}

bool KeyboardController::isExtendedKey(int vk) noexcept {
    switch (vk) {
    case VK_UP:
    case VK_DOWN:
    case VK_LEFT:
    case VK_RIGHT:
    case VK_HOME:
    case VK_END:
    case VK_PRIOR:
    case VK_NEXT:
    case VK_INSERT:
    case VK_DELETE:
    case VK_RCONTROL:
    case VK_RMENU:
    case VK_LWIN:
    case VK_RWIN:
    case VK_APPS:
    case VK_DIVIDE:
    case VK_NUMLOCK:
        return true;
    default:
        return false;
    }
}

bool KeyboardController::keyDown(int vk_code, int) {
    if (vk_code <= 0 || vk_code > 255) return false;

    std::lock_guard lock(mutex_);
    held_keys_.insert(vk_code);
    if (simulated_) return true;

    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = static_cast<WORD>(vk_code);
    in.ki.wScan = static_cast<WORD>(MapVirtualKeyW(vk_code, MAPVK_VK_TO_VSC));
    if (isExtendedKey(vk_code)) {
        in.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    }

    return SendInput(1, &in, sizeof(INPUT)) == 1;
}

bool KeyboardController::keyUp(int vk_code, int) {
    if (vk_code <= 0 || vk_code > 255) return false;

    std::lock_guard lock(mutex_);
    held_keys_.erase(vk_code);
    if (simulated_) return true;

    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = static_cast<WORD>(vk_code);
    in.ki.wScan = static_cast<WORD>(MapVirtualKeyW(vk_code, MAPVK_VK_TO_VSC));
    in.ki.dwFlags = KEYEVENTF_KEYUP;
    if (isExtendedKey(vk_code)) {
        in.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    }

    return SendInput(1, &in, sizeof(INPUT)) == 1;
}

bool KeyboardController::keyPress(int vk_code, int modifiers) {
    bool down = keyDown(vk_code, modifiers);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    bool up = keyUp(vk_code, modifiers);
    return down && up;
}

bool KeyboardController::sendText(const std::string& utf8_text) {
    if (utf8_text.empty()) return true;
    if (simulated_) return true;

    int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8_text.data(), static_cast<int>(utf8_text.size()), nullptr, 0);
    if (wlen <= 0) return false;

    std::wstring wstr(wlen, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8_text.data(), static_cast<int>(utf8_text.size()), wstr.data(), wlen);

    std::vector<INPUT> inputs;
    inputs.reserve(wstr.size() * 2);

    for (wchar_t ch : wstr) {
        if (ch == L'\r') continue; // Handle carriage returns if needed
        INPUT down{};
        down.type = INPUT_KEYBOARD;
        down.ki.wScan = ch;
        down.ki.dwFlags = KEYEVENTF_UNICODE;
        inputs.push_back(down);

        INPUT up{};
        up.type = INPUT_KEYBOARD;
        up.ki.wScan = ch;
        up.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
        inputs.push_back(up);
    }

    if (inputs.empty()) return true;
    return SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT)) == inputs.size();
}

void KeyboardController::releaseAll() {
    std::lock_guard lock(mutex_);
    if (held_keys_.empty()) return;

    if (simulated_) {
        held_keys_.clear();
        return;
    }

    std::vector<INPUT> inputs;
    inputs.reserve(held_keys_.size());

    for (int vk : held_keys_) {
        INPUT in{};
        in.type = INPUT_KEYBOARD;
        in.ki.wVk = static_cast<WORD>(vk);
        in.ki.wScan = static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
        in.ki.dwFlags = KEYEVENTF_KEYUP;
        if (isExtendedKey(vk)) {
            in.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
        }
        inputs.push_back(in);
    }

    held_keys_.clear();
    if (!inputs.empty()) {
        SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
    }
}

std::set<int> KeyboardController::heldKeys() const {
    std::lock_guard lock(mutex_);
    return held_keys_;
}

} // namespace windroid
