#pragma once

#include "CoordinateMapper.h"
#include "InputSessionManager.h"
#include "InputValidator.h"
#include "KeyboardController.h"
#include "MouseController.h"
#include <atomic>
#include <functional>
#include <memory>
#include <string_view>

namespace windroid {

class InputController {
public:
    struct Statistics {
        std::uint64_t events_received{0};
        std::uint64_t events_injected{0};
        std::uint64_t events_rejected{0};
        std::uint64_t mouse_moves{0};
        std::uint64_t mouse_clicks{0};
        std::uint64_t key_events{0};
        std::uint64_t text_events{0};
    };

    using ControlCallback = std::function<void(const std::string& session_id, protocol::ControlAction action)>;

    InputController();
    ~InputController();

    bool handleReliableMessage(std::string_view raw_json);
    bool handlePointerMessage(std::string_view raw_json);

    void setControlCallback(ControlCallback cb);

    InputSessionManager& sessionManager() noexcept { return session_manager_; }
    CoordinateMapper& coordinateMapper() noexcept { return mapper_; }
    MouseController& mouseController() noexcept { return mouse_; }
    KeyboardController& keyboardController() noexcept { return keyboard_; }
    InputValidator& validator() noexcept { return validator_; }

    Statistics statistics() const noexcept;
    void resetStatistics() noexcept;

private:
    bool dispatchMessage(const protocol::InputMessage& msg);

    CoordinateMapper mapper_;
    MouseController mouse_;
    KeyboardController keyboard_;
    InputValidator validator_;
    InputSessionManager session_manager_;

    ControlCallback control_callback_;
    mutable std::mutex stats_mutex_;
    Statistics stats_;
};

} // namespace windroid
