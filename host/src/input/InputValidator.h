#pragma once

#include "input_protocol.h"
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace windroid {

enum class ValidationStatus {
    Ok,
    OversizedPayload,
    MalformedJson,
    UnsupportedVersion,
    UnauthorizedSession,
    DuplicateOrReorderedSequence,
    ExpiredTimestamp,
    FutureTimestamp,
    InvalidCoordinates,
    UnsupportedButton,
    UnsupportedAction,
    UnsupportedKey,
    OversizedText,
    UnknownType
};

inline const char* validation_status_name(ValidationStatus status) noexcept {
    switch (status) {
    case ValidationStatus::Ok: return "ok";
    case ValidationStatus::OversizedPayload: return "oversized_payload";
    case ValidationStatus::MalformedJson: return "malformed_json";
    case ValidationStatus::UnsupportedVersion: return "unsupported_version";
    case ValidationStatus::UnauthorizedSession: return "unauthorized_session";
    case ValidationStatus::DuplicateOrReorderedSequence: return "duplicate_or_reordered_seq";
    case ValidationStatus::ExpiredTimestamp: return "expired_timestamp";
    case ValidationStatus::FutureTimestamp: return "future_timestamp";
    case ValidationStatus::InvalidCoordinates: return "invalid_coordinates";
    case ValidationStatus::UnsupportedButton: return "unsupported_button";
    case ValidationStatus::UnsupportedAction: return "unsupported_action";
    case ValidationStatus::UnsupportedKey: return "unsupported_key";
    case ValidationStatus::OversizedText: return "oversized_text";
    case ValidationStatus::UnknownType: return "unknown_type";
    }
    return "unknown";
}

class InputValidator {
public:
    enum class ChannelType {
        Reliable,
        Pointer
    };

    InputValidator() = default;

    void resetSequenceTracking();

    ValidationStatus validate(
        std::string_view raw_json,
        const std::string& expected_session_id,
        ChannelType channel,
        protocol::InputMessage& out_message,
        std::uint64_t current_time_ms = 0);

private:
    mutable std::mutex mutex_;
    std::uint64_t last_reliable_seq_{0};
    std::uint64_t last_pointer_seq_{0};
    bool has_reliable_seq_{false};
    bool has_pointer_seq_{false};
};

} // namespace windroid
