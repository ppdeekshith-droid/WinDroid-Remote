#pragma once

#include <cstdint>
#include <string>

namespace windroid::protocol {

inline constexpr std::uint32_t kProtocolVersion = 1;

enum class MessageType : std::uint8_t {
    Hello = 1,
    PairingRequest = 2,
    PairingResponse = 3,
    SessionOffer = 4,
    SessionAnswer = 5,
    IceCandidate = 6,
    InputEvent = 7,
    SessionClose = 8,
};

struct Hello {
    std::uint32_t protocol_version{kProtocolVersion};
    std::string device_id;
};

inline const char* message_type_name(MessageType type) noexcept {
    switch (type) {
    case MessageType::Hello: return "hello";
    case MessageType::PairingRequest: return "pairing_request";
    case MessageType::PairingResponse: return "pairing_response";
    case MessageType::SessionOffer: return "session_offer";
    case MessageType::SessionAnswer: return "session_answer";
    case MessageType::IceCandidate: return "ice_candidate";
    case MessageType::InputEvent: return "input_event";
    case MessageType::SessionClose: return "session_close";
    }
    return "unknown";
}

} // namespace windroid::protocol
