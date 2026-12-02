#include "InputController.h"

namespace windroid {

InputController::InputController() {
    session_manager_.setRevocationCallback([this]() {
        mouse_.releaseAll();
        keyboard_.releaseAll();
        validator_.resetSequenceTracking();
    });
}

InputController::~InputController() {
    session_manager_.revokeInput();
}

void InputController::setControlCallback(ControlCallback cb) {
    control_callback_ = std::move(cb);
}

bool InputController::handleReliableMessage(std::string_view raw_json) {
    {
        std::lock_guard lock(stats_mutex_);
        ++stats_.events_received;
    }

    std::string expected_sid = session_manager_.activeSessionId();
    protocol::InputMessage msg;
    ValidationStatus status = validator_.validate(
        raw_json, expected_sid, InputValidator::ChannelType::Reliable, msg);

    if (status != ValidationStatus::Ok) {
        std::lock_guard lock(stats_mutex_);
        ++stats_.events_rejected;
        return false;
    }

    if (msg.type == protocol::InputEventType::Control) {
        if (control_callback_) {
            control_callback_(msg.session_id, msg.control.action);
        }
        std::lock_guard lock(stats_mutex_);
        ++stats_.events_injected;
        return true;
    }

    if (!session_manager_.isInputAuthorized(msg.session_id)) {
        std::lock_guard lock(stats_mutex_);
        ++stats_.events_rejected;
        return false;
    }

    return dispatchMessage(msg);
}

bool InputController::handlePointerMessage(std::string_view raw_json) {
    {
        std::lock_guard lock(stats_mutex_);
        ++stats_.events_received;
    }

    std::string expected_sid = session_manager_.activeSessionId();
    protocol::InputMessage msg;
    ValidationStatus status = validator_.validate(
        raw_json, expected_sid, InputValidator::ChannelType::Pointer, msg);

    if (status != ValidationStatus::Ok) {
        std::lock_guard lock(stats_mutex_);
        ++stats_.events_rejected;
        return false;
    }

    if (!session_manager_.isInputAuthorized(msg.session_id)) {
        std::lock_guard lock(stats_mutex_);
        ++stats_.events_rejected;
        return false;
    }

    return dispatchMessage(msg);
}

bool InputController::dispatchMessage(const protocol::InputMessage& msg) {
    bool ok = false;
    switch (msg.type) {
    case protocol::InputEventType::MouseMove: {
        if (msg.mouse_move.is_relative) {
            int dx = 0, dy = 0;
            mapper_.mapRelative(msg.mouse_move.dx, msg.mouse_move.dy, dx, dy);
            ok = mouse_.moveRelative(dx, dy);
        } else {
            int px = 0, py = 0, ax = 0, ay = 0;
            if (mapper_.mapNormalizedToVirtualDesktop(
                    msg.mouse_move.x, msg.mouse_move.y, msg.mouse_move.monitor_index, px, py, ax, ay)) {
                ok = mouse_.moveAbsolute(ax, ay);
            }
        }
        if (ok) {
            std::lock_guard lock(stats_mutex_);
            ++stats_.mouse_moves;
            ++stats_.events_injected;
        }
        break;
    }
    case protocol::InputEventType::MouseButton: {
        int px = 0, py = 0, ax = 0, ay = 0;
        if (mapper_.mapNormalizedToVirtualDesktop(
                msg.mouse_button.x, msg.mouse_button.y, msg.mouse_button.monitor_index, px, py, ax, ay)) {
            mouse_.moveAbsolute(ax, ay);
        }

        std::uint32_t btn_flag = 0;
        switch (msg.mouse_button.button) {
        case protocol::MouseButton::Left: btn_flag = MouseController::ButtonLeft; break;
        case protocol::MouseButton::Right: btn_flag = MouseController::ButtonRight; break;
        case protocol::MouseButton::Middle: btn_flag = MouseController::ButtonMiddle; break;
        default: break;
        }

        switch (msg.mouse_button.action) {
        case protocol::MouseAction::Down: ok = mouse_.buttonDown(btn_flag); break;
        case protocol::MouseAction::Up: ok = mouse_.buttonUp(btn_flag); break;
        case protocol::MouseAction::Click: ok = mouse_.click(btn_flag); break;
        case protocol::MouseAction::DoubleClick: ok = mouse_.doubleClick(btn_flag); break;
        default: break;
        }

        if (ok) {
            std::lock_guard lock(stats_mutex_);
            ++stats_.mouse_clicks;
            ++stats_.events_injected;
        }
        break;
    }
    case protocol::InputEventType::MouseScroll: {
        int px = 0, py = 0, ax = 0, ay = 0;
        if (mapper_.mapNormalizedToVirtualDesktop(
                msg.mouse_scroll.x, msg.mouse_scroll.y, msg.mouse_scroll.monitor_index, px, py, ax, ay)) {
            mouse_.moveAbsolute(ax, ay);
        }
        ok = mouse_.scroll(msg.mouse_scroll.dx, msg.mouse_scroll.dy);
        if (ok) {
            std::lock_guard lock(stats_mutex_);
            ++stats_.events_injected;
        }
        break;
    }
    case protocol::InputEventType::Key: {
        switch (msg.key.action) {
        case protocol::KeyAction::Down:
            ok = keyboard_.keyDown(msg.key.key_code, msg.key.modifiers);
            break;
        case protocol::KeyAction::Up:
            ok = keyboard_.keyUp(msg.key.key_code, msg.key.modifiers);
            break;
        default:
            break;
        }
        if (ok) {
            std::lock_guard lock(stats_mutex_);
            ++stats_.key_events;
            ++stats_.events_injected;
        }
        break;
    }
    case protocol::InputEventType::Text: {
        ok = keyboard_.sendText(msg.text.text);
        if (ok) {
            std::lock_guard lock(stats_mutex_);
            ++stats_.text_events;
            ++stats_.events_injected;
        }
        break;
    }
    default:
        break;
    }

    if (!ok) {
        std::lock_guard lock(stats_mutex_);
        ++stats_.events_rejected;
    }
    return ok;
}

InputController::Statistics InputController::statistics() const noexcept {
    std::lock_guard lock(stats_mutex_);
    return stats_;
}

void InputController::resetStatistics() noexcept {
    std::lock_guard lock(stats_mutex_);
    stats_ = Statistics{};
}

} // namespace windroid
