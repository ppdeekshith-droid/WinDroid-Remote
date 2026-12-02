#include "InputValidator.h"
#include <chrono>

namespace windroid {

void InputValidator::resetSequenceTracking() {
    std::lock_guard lock(mutex_);
    last_reliable_seq_ = 0;
    last_pointer_seq_ = 0;
    has_reliable_seq_ = false;
    has_pointer_seq_ = false;
}

ValidationStatus InputValidator::validate(
    std::string_view raw_json,
    const std::string& expected_session_id,
    ChannelType channel,
    protocol::InputMessage& out_message,
    std::uint64_t current_time_ms) {

    if (raw_json.size() > protocol::kMaxInputPayloadBytes) {
        return ValidationStatus::OversizedPayload;
    }

    if (!protocol::deserialize_input_message(raw_json, out_message)) {
        return ValidationStatus::MalformedJson;
    }

    if (out_message.version != protocol::kInputProtocolVersion) {
        return ValidationStatus::UnsupportedVersion;
    }

    if (expected_session_id.empty() || out_message.session_id != expected_session_id) {
        return ValidationStatus::UnauthorizedSession;
    }

    // Sequence check per channel
    {
        std::lock_guard lock(mutex_);
        if (channel == ChannelType::Reliable) {
            if (has_reliable_seq_ && out_message.seq <= last_reliable_seq_) {
                return ValidationStatus::DuplicateOrReorderedSequence;
            }
            last_reliable_seq_ = out_message.seq;
            has_reliable_seq_ = true;
        } else {
            if (has_pointer_seq_ && out_message.seq <= last_pointer_seq_) {
                return ValidationStatus::DuplicateOrReorderedSequence;
            }
            last_pointer_seq_ = out_message.seq;
            has_pointer_seq_ = true;
        }
    }

    // Timestamp check
    if (current_time_ms == 0) {
        current_time_ms = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count());
    }

    if (out_message.timestamp_ms > 0) {
        if (out_message.timestamp_ms + protocol::kMaxClockSkewMs < current_time_ms) {
            return ValidationStatus::ExpiredTimestamp;
        }
        if (out_message.timestamp_ms > current_time_ms + protocol::kMaxFutureClockSkewMs) {
            return ValidationStatus::FutureTimestamp;
        }
    }

    // Type-specific validation
    switch (out_message.type) {
    case protocol::InputEventType::MouseMove: {
        const auto& ev = out_message.mouse_move;
        if (!std::isfinite(ev.x) || !std::isfinite(ev.y) || !std::isfinite(ev.dx) || !std::isfinite(ev.dy)) {
            return ValidationStatus::InvalidCoordinates;
        }
        if (!ev.is_relative) {
            if (ev.x < 0.0 || ev.x > 1.0 || ev.y < 0.0 || ev.y > 1.0) {
                return ValidationStatus::InvalidCoordinates;
            }
        }
        break;
    }
    case protocol::InputEventType::MouseButton: {
        const auto& ev = out_message.mouse_button;
        if (ev.button == protocol::MouseButton::None) {
            return ValidationStatus::UnsupportedButton;
        }
        if (ev.action == protocol::MouseAction::None) {
            return ValidationStatus::UnsupportedAction;
        }
        if (!std::isfinite(ev.x) || !std::isfinite(ev.y)) {
            return ValidationStatus::InvalidCoordinates;
        }
        if (ev.x < 0.0 || ev.x > 1.0 || ev.y < 0.0 || ev.y > 1.0) {
            return ValidationStatus::InvalidCoordinates;
        }
        break;
    }
    case protocol::InputEventType::MouseScroll: {
        const auto& ev = out_message.mouse_scroll;
        if (!std::isfinite(ev.dx) || !std::isfinite(ev.dy) || !std::isfinite(ev.x) || !std::isfinite(ev.y)) {
            return ValidationStatus::InvalidCoordinates;
        }
        break;
    }
    case protocol::InputEventType::Key: {
        const auto& ev = out_message.key;
        if (ev.key_code <= 0 || ev.key_code > 255) {
            return ValidationStatus::UnsupportedKey;
        }
        if (ev.action == protocol::KeyAction::None) {
            return ValidationStatus::UnsupportedAction;
        }
        break;
    }
    case protocol::InputEventType::Text: {
        if (out_message.text.text.size() > protocol::kMaxTextLength) {
            return ValidationStatus::OversizedText;
        }
        break;
    }
    case protocol::InputEventType::Control: {
        if (out_message.control.action == protocol::ControlAction::None) {
            return ValidationStatus::UnsupportedAction;
        }
        break;
    }
    case protocol::InputEventType::Unknown:
    default:
        return ValidationStatus::UnknownType;
    }

    return ValidationStatus::Ok;
}

} // namespace windroid
