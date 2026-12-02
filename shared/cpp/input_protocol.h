#pragma once

#include <cmath>
#include <cstdint>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace windroid::protocol {

inline constexpr std::uint32_t kInputProtocolVersion = 1;
inline constexpr std::size_t kMaxInputPayloadBytes = 16384;
inline constexpr std::size_t kMaxTextLength = 256;
inline constexpr std::uint64_t kMaxClockSkewMs = 5000;
inline constexpr std::uint64_t kMaxFutureClockSkewMs = 2000;

enum class InputEventType {
    Unknown,
    MouseMove,
    MouseButton,
    MouseScroll,
    Key,
    Text,
    Control
};

enum class MouseButton {
    None,
    Left,
    Right,
    Middle
};

enum class MouseAction {
    None,
    Down,
    Up,
    Click,
    DoubleClick
};

enum class KeyAction {
    None,
    Down,
    Up
};

enum class ControlAction {
    None,
    RequestControl,
    ReleaseControl,
    ControlGranted,
    ControlRevoked,
    Heartbeat
};

struct MouseMoveEvent {
    double x{0.0};
    double y{0.0};
    double dx{0.0};
    double dy{0.0};
    int monitor_index{0};
    bool is_relative{false};
};

struct MouseButtonEvent {
    MouseButton button{MouseButton::None};
    MouseAction action{MouseAction::None};
    double x{0.0};
    double y{0.0};
    int monitor_index{0};
};

struct MouseScrollEvent {
    double dx{0.0};
    double dy{0.0};
    double x{0.0};
    double y{0.0};
    int monitor_index{0};
};

struct KeyEvent {
    int key_code{0}; // Windows Virtual-Key code (VK_*)
    KeyAction action{KeyAction::None};
    int modifiers{0}; // 1=Shift, 2=Control, 4=Alt, 8=Meta
};

struct TextEvent {
    std::string text;
};

struct ControlEvent {
    ControlAction action{ControlAction::None};
};

struct InputMessage {
    std::uint32_t version{kInputProtocolVersion};
    std::string session_id;
    std::uint64_t seq{0};
    std::uint64_t timestamp_ms{0};
    InputEventType type{InputEventType::Unknown};

    MouseMoveEvent mouse_move;
    MouseButtonEvent mouse_button;
    MouseScrollEvent mouse_scroll;
    KeyEvent key;
    TextEvent text;
    ControlEvent control;
};

inline const char* input_event_type_name(InputEventType type) noexcept {
    switch (type) {
    case InputEventType::MouseMove: return "mouse_move";
    case InputEventType::MouseButton: return "mouse_button";
    case InputEventType::MouseScroll: return "mouse_scroll";
    case InputEventType::Key: return "key";
    case InputEventType::Text: return "text";
    case InputEventType::Control: return "control";
    case InputEventType::Unknown: default: return "unknown";
    }
}

inline InputEventType parse_input_event_type(std::string_view name) noexcept {
    if (name == "mouse_move") return InputEventType::MouseMove;
    if (name == "mouse_button") return InputEventType::MouseButton;
    if (name == "mouse_scroll") return InputEventType::MouseScroll;
    if (name == "key") return InputEventType::Key;
    if (name == "text") return InputEventType::Text;
    if (name == "control") return InputEventType::Control;
    return InputEventType::Unknown;
}

inline const char* mouse_button_name(MouseButton button) noexcept {
    switch (button) {
    case MouseButton::Left: return "left";
    case MouseButton::Right: return "right";
    case MouseButton::Middle: return "middle";
    case MouseButton::None: default: return "none";
    }
}

inline MouseButton parse_mouse_button(std::string_view name) noexcept {
    if (name == "left") return MouseButton::Left;
    if (name == "right") return MouseButton::Right;
    if (name == "middle") return MouseButton::Middle;
    return MouseButton::None;
}

inline const char* mouse_action_name(MouseAction action) noexcept {
    switch (action) {
    case MouseAction::Down: return "down";
    case MouseAction::Up: return "up";
    case MouseAction::Click: return "click";
    case MouseAction::DoubleClick: return "double_click";
    case MouseAction::None: default: return "none";
    }
}

inline MouseAction parse_mouse_action(std::string_view name) noexcept {
    if (name == "down") return MouseAction::Down;
    if (name == "up") return MouseAction::Up;
    if (name == "click") return MouseAction::Click;
    if (name == "double_click") return MouseAction::DoubleClick;
    return MouseAction::None;
}

inline const char* key_action_name(KeyAction action) noexcept {
    switch (action) {
    case KeyAction::Down: return "down";
    case KeyAction::Up: return "up";
    case KeyAction::None: default: return "none";
    }
}

inline KeyAction parse_key_action(std::string_view name) noexcept {
    if (name == "down") return KeyAction::Down;
    if (name == "up") return KeyAction::Up;
    return KeyAction::None;
}

inline const char* control_action_name(ControlAction action) noexcept {
    switch (action) {
    case ControlAction::RequestControl: return "request_control";
    case ControlAction::ReleaseControl: return "release_control";
    case ControlAction::ControlGranted: return "control_granted";
    case ControlAction::ControlRevoked: return "control_revoked";
    case ControlAction::Heartbeat: return "heartbeat";
    case ControlAction::None: default: return "none";
    }
}

inline ControlAction parse_control_action(std::string_view name) noexcept {
    if (name == "request_control") return ControlAction::RequestControl;
    if (name == "release_control") return ControlAction::ReleaseControl;
    if (name == "control_granted") return ControlAction::ControlGranted;
    if (name == "control_revoked") return ControlAction::ControlRevoked;
    if (name == "heartbeat") return ControlAction::Heartbeat;
    return ControlAction::None;
}

// Lightweight JSON serialization
inline std::string escape_json(std::string_view str) {
    std::string out;
    out.reserve(str.size() + 8);
    for (char c : str) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char buf[8];
                snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned char>(c));
                out += buf;
            } else {
                out += c;
            }
            break;
        }
    }
    return out;
}

inline std::string serialize_input_message(const InputMessage& msg) {
    std::ostringstream ss;
    ss << "{\"v\":" << msg.version
       << ",\"sid\":\"" << escape_json(msg.session_id) << "\""
       << ",\"seq\":" << msg.seq
       << ",\"ts\":" << msg.timestamp_ms
       << ",\"type\":\"" << input_event_type_name(msg.type) << "\"";

    switch (msg.type) {
    case InputEventType::MouseMove:
        ss << ",\"x\":" << msg.mouse_move.x
           << ",\"y\":" << msg.mouse_move.y
           << ",\"dx\":" << msg.mouse_move.dx
           << ",\"dy\":" << msg.mouse_move.dy
           << ",\"mon\":" << msg.mouse_move.monitor_index
           << ",\"rel\":" << (msg.mouse_move.is_relative ? "true" : "false");
        break;
    case InputEventType::MouseButton:
        ss << ",\"btn\":\"" << mouse_button_name(msg.mouse_button.button) << "\""
           << ",\"act\":\"" << mouse_action_name(msg.mouse_button.action) << "\""
           << ",\"x\":" << msg.mouse_button.x
           << ",\"y\":" << msg.mouse_button.y
           << ",\"mon\":" << msg.mouse_button.monitor_index;
        break;
    case InputEventType::MouseScroll:
        ss << ",\"dx\":" << msg.mouse_scroll.dx
           << ",\"dy\":" << msg.mouse_scroll.dy
           << ",\"x\":" << msg.mouse_scroll.x
           << ",\"y\":" << msg.mouse_scroll.y
           << ",\"mon\":" << msg.mouse_scroll.monitor_index;
        break;
    case InputEventType::Key:
        ss << ",\"code\":" << msg.key.key_code
           << ",\"act\":\"" << key_action_name(msg.key.action) << "\""
           << ",\"mod\":" << msg.key.modifiers;
        break;
    case InputEventType::Text:
        ss << ",\"text\":\"" << escape_json(msg.text.text) << "\"";
        break;
    case InputEventType::Control:
        ss << ",\"act\":\"" << control_action_name(msg.control.action) << "\"";
        break;
    case InputEventType::Unknown:
    default:
        break;
    }
    ss << "}";
    return ss.str();
}

// Lightweight JSON parser helper for InputMessage
namespace detail {
inline void skip_whitespace(std::string_view json, std::size_t& pos) {
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' || json[pos] == '\n')) {
        ++pos;
    }
}

inline std::string parse_string(std::string_view json, std::size_t& pos) {
    skip_whitespace(json, pos);
    if (pos >= json.size() || json[pos] != '"') return {};
    ++pos;
    std::string result;
    while (pos < json.size() && json[pos] != '"') {
        if (json[pos] == '\\' && pos + 1 < json.size()) {
            ++pos;
            switch (json[pos]) {
            case '"': result += '"'; break;
            case '\\': result += '\\'; break;
            case 'n': result += '\n'; break;
            case 'r': result += '\r'; break;
            case 't': result += '\t'; break;
            case 'b': result += '\b'; break;
            case 'f': result += '\f'; break;
            case 'u': {
                if (pos + 4 < json.size()) {
                    unsigned int codepoint = 0;
                    for (int i = 1; i <= 4; ++i) {
                        char h = json[pos + i];
                        codepoint <<= 4;
                        if (h >= '0' && h <= '9') codepoint |= (h - '0');
                        else if (h >= 'a' && h <= 'f') codepoint |= (h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') codepoint |= (h - 'A' + 10);
                    }
                    pos += 4;
                    if (codepoint <= 0x7F) {
                        result += static_cast<char>(codepoint);
                    } else if (codepoint <= 0x7FF) {
                        result += static_cast<char>(0xC0 | ((codepoint >> 6) & 0x1F));
                        result += static_cast<char>(0x80 | (codepoint & 0x3F));
                    } else {
                        result += static_cast<char>(0xE0 | ((codepoint >> 12) & 0x0F));
                        result += static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F));
                        result += static_cast<char>(0x80 | (codepoint & 0x3F));
                    }
                }
                break;
            }
            default: result += json[pos]; break;
            }
        } else {
            result += json[pos];
        }
        ++pos;
    }
    if (pos < json.size() && json[pos] == '"') ++pos;
    return result;
}

inline double parse_number(std::string_view json, std::size_t& pos) {
    skip_whitespace(json, pos);
    std::size_t start = pos;
    if (pos < json.size() && (json[pos] == '-' || json[pos] == '+')) ++pos;
    while (pos < json.size() && ((json[pos] >= '0' && json[pos] <= '9') || json[pos] == '.' || json[pos] == 'e' || json[pos] == 'E' || json[pos] == '-' || json[pos] == '+')) {
        ++pos;
    }
    if (start == pos) return 0.0;
    std::string s(json.substr(start, pos - start));
    try {
        return std::stod(s);
    } catch (...) {
        return 0.0;
    }
}

inline bool parse_bool(std::string_view json, std::size_t& pos) {
    skip_whitespace(json, pos);
    if (json.substr(pos, 4) == "true") {
        pos += 4;
        return true;
    }
    if (json.substr(pos, 5) == "false") {
        pos += 5;
        return false;
    }
    return false;
}
} // namespace detail

inline bool deserialize_input_message(std::string_view json, InputMessage& out) {
    if (json.size() > kMaxInputPayloadBytes || json.empty()) return false;
    std::size_t pos = 0;
    detail::skip_whitespace(json, pos);
    if (pos >= json.size() || json[pos] != '{') return false;
    ++pos;

    out = InputMessage{};

    while (pos < json.size()) {
        detail::skip_whitespace(json, pos);
        if (pos >= json.size() || json[pos] == '}') {
            ++pos;
            break;
        }
        std::string key = detail::parse_string(json, pos);
        detail::skip_whitespace(json, pos);
        if (pos >= json.size() || json[pos] != ':') return false;
        ++pos;
        detail::skip_whitespace(json, pos);

        if (key == "v") {
            out.version = static_cast<std::uint32_t>(detail::parse_number(json, pos));
        } else if (key == "sid") {
            out.session_id = detail::parse_string(json, pos);
        } else if (key == "seq") {
            out.seq = static_cast<std::uint64_t>(detail::parse_number(json, pos));
        } else if (key == "ts") {
            out.timestamp_ms = static_cast<std::uint64_t>(detail::parse_number(json, pos));
        } else if (key == "type" || key == "t") {
            out.type = parse_input_event_type(detail::parse_string(json, pos));
        } else if (key == "x") {
            double v = detail::parse_number(json, pos);
            out.mouse_move.x = v;
            out.mouse_button.x = v;
            out.mouse_scroll.x = v;
        } else if (key == "y") {
            double v = detail::parse_number(json, pos);
            out.mouse_move.y = v;
            out.mouse_button.y = v;
            out.mouse_scroll.y = v;
        } else if (key == "dx") {
            double v = detail::parse_number(json, pos);
            out.mouse_move.dx = v;
            out.mouse_scroll.dx = v;
        } else if (key == "dy") {
            double v = detail::parse_number(json, pos);
            out.mouse_move.dy = v;
            out.mouse_scroll.dy = v;
        } else if (key == "rel") {
            out.mouse_move.is_relative = detail::parse_bool(json, pos);
        } else if (key == "mon") {
            int m = static_cast<int>(detail::parse_number(json, pos));
            out.mouse_move.monitor_index = m;
            out.mouse_button.monitor_index = m;
            out.mouse_scroll.monitor_index = m;
        } else if (key == "btn") {
            out.mouse_button.button = parse_mouse_button(detail::parse_string(json, pos));
        } else if (key == "act") {
            std::string a = detail::parse_string(json, pos);
            out.mouse_button.action = parse_mouse_action(a);
            out.key.action = parse_key_action(a);
            out.control.action = parse_control_action(a);
        } else if (key == "code") {
            out.key.key_code = static_cast<int>(detail::parse_number(json, pos));
        } else if (key == "mod") {
            out.key.modifiers = static_cast<int>(detail::parse_number(json, pos));
        } else if (key == "text") {
            out.text.text = detail::parse_string(json, pos);
        } else {
            // Skip unknown value
            if (json[pos] == '"') {
                detail::parse_string(json, pos);
            } else if (json[pos] == '{' || json[pos] == '[') {
                int depth = 0;
                while (pos < json.size()) {
                    if (json[pos] == '{' || json[pos] == '[') ++depth;
                    else if (json[pos] == '}' || json[pos] == ']') {
                        --depth;
                        if (depth == 0) { ++pos; break; }
                    }
                    ++pos;
                }
            } else {
                while (pos < json.size() && json[pos] != ',' && json[pos] != '}') ++pos;
            }
        }

        detail::skip_whitespace(json, pos);
        if (pos < json.size() && json[pos] == ',') ++pos;
    }
    return true;
}

} // namespace windroid::protocol
