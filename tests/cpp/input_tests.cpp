#include "input/CoordinateMapper.h"
#include "input/InputController.h"
#include "input/InputSessionManager.h"
#include "input/InputValidator.h"
#include "input/KeyboardController.h"
#include "input/MouseController.h"
#include "input_protocol.h"

#include <cassert>
#include <chrono>
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

namespace {

void check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << std::endl;
        std::exit(1);
    }
}

void testProtocolSerialization() {
    using namespace windroid::protocol;

    // Test MouseMove serialization and deserialization
    {
        InputMessage msg;
        msg.version = 1;
        msg.session_id = "sess-123";
        msg.seq = 42;
        msg.timestamp_ms = 1700000000000ULL;
        msg.type = InputEventType::MouseMove;
        msg.mouse_move.x = 0.5;
        msg.mouse_move.y = 0.25;
        msg.mouse_move.dx = 10.0;
        msg.mouse_move.dy = -5.0;
        msg.mouse_move.monitor_index = 1;
        msg.mouse_move.is_relative = false;

        std::string json = serialize_input_message(msg);
        check(!json.empty(), "serialize_input_message should not be empty");

        InputMessage parsed;
        bool ok = deserialize_input_message(json, parsed);
        check(ok, "deserialize_input_message mouse_move failed");
        check(parsed.version == 1, "version mismatch");
        check(parsed.session_id == "sess-123", "session_id mismatch");
        check(parsed.seq == 42, "seq mismatch");
        check(parsed.timestamp_ms == 1700000000000ULL, "timestamp mismatch");
        check(parsed.type == InputEventType::MouseMove, "type mismatch");
        check(std::abs(parsed.mouse_move.x - 0.5) < 0.001, "x mismatch");
        check(std::abs(parsed.mouse_move.y - 0.25) < 0.001, "y mismatch");
        check(parsed.mouse_move.monitor_index == 1, "monitor_index mismatch");
        check(!parsed.mouse_move.is_relative, "is_relative mismatch");
    }

    // Test MouseButton serialization and deserialization
    {
        InputMessage msg;
        msg.version = 1;
        msg.session_id = "sess-456";
        msg.seq = 100;
        msg.timestamp_ms = 1700000001000ULL;
        msg.type = InputEventType::MouseButton;
        msg.mouse_button.button = MouseButton::Right;
        msg.mouse_button.action = MouseAction::DoubleClick;
        msg.mouse_button.x = 0.8;
        msg.mouse_button.y = 0.9;
        msg.mouse_button.monitor_index = 0;

        std::string json = serialize_input_message(msg);
        InputMessage parsed;
        bool ok = deserialize_input_message(json, parsed);
        check(ok, "deserialize_input_message mouse_button failed");
        check(parsed.type == InputEventType::MouseButton, "type mismatch");
        check(parsed.mouse_button.button == MouseButton::Right, "button mismatch");
        check(parsed.mouse_button.action == MouseAction::DoubleClick, "action mismatch");
        check(std::abs(parsed.mouse_button.x - 0.8) < 0.001, "x mismatch");
    }

    // Test Key serialization and deserialization
    {
        InputMessage msg;
        msg.version = 1;
        msg.session_id = "sess-789";
        msg.seq = 200;
        msg.timestamp_ms = 1700000002000ULL;
        msg.type = InputEventType::Key;
        msg.key.key_code = 0x41; // 'A'
        msg.key.action = KeyAction::Down;
        msg.key.modifiers = 3;

        std::string json = serialize_input_message(msg);
        InputMessage parsed;
        bool ok = deserialize_input_message(json, parsed);
        check(ok, "deserialize_input_message key failed");
        check(parsed.type == InputEventType::Key, "type mismatch");
        check(parsed.key.key_code == 0x41, "key_code mismatch");
        check(parsed.key.action == KeyAction::Down, "action mismatch");
        check(parsed.key.modifiers == 3, "modifiers mismatch");
    }

    // Test Text serialization and deserialization with Unicode
    {
        InputMessage msg;
        msg.version = 1;
        msg.session_id = "sess-uni";
        msg.seq = 300;
        msg.timestamp_ms = 1700000003000ULL;
        msg.type = InputEventType::Text;
        msg.text.text = "Hello WinDroid! \xC2\xA9 2026"; // copyright symbol

        std::string json = serialize_input_message(msg);
        InputMessage parsed;
        bool ok = deserialize_input_message(json, parsed);
        check(ok, "deserialize_input_message text failed");
        check(parsed.type == InputEventType::Text, "type mismatch");
        check(parsed.text.text == msg.text.text, "text content mismatch");
    }

    // Test Control serialization and deserialization
    {
        InputMessage msg;
        msg.version = 1;
        msg.session_id = "sess-ctl";
        msg.seq = 400;
        msg.timestamp_ms = 1700000004000ULL;
        msg.type = InputEventType::Control;
        msg.control.action = ControlAction::RequestControl;

        std::string json = serialize_input_message(msg);
        InputMessage parsed;
        bool ok = deserialize_input_message(json, parsed);
        check(ok, "deserialize_input_message control failed");
        check(parsed.type == InputEventType::Control, "type mismatch");
        check(parsed.control.action == ControlAction::RequestControl, "action mismatch");
    }

    std::cout << "PASS: testProtocolSerialization" << std::endl;
}

void testCoordinateMapping() {
    windroid::CoordinateMapper mapper;

    // Simulate two monitors:
    // Monitor 0: Primary 1920x1080 at (0, 0)
    // Monitor 1: Secondary 1920x1080 at (1920, 0)
    std::vector<windroid::MonitorInfo> monitors(2);
    monitors[0].handle = reinterpret_cast<HMONITOR>(1);
    monitors[0].primary = true;
    monitors[0].bounds = RECT{0, 0, 1920, 1080};

    monitors[1].handle = reinterpret_cast<HMONITOR>(2);
    monitors[1].primary = false;
    monitors[1].bounds = RECT{1920, 0, 3840, 1080};

    mapper.setMonitors(monitors);

    // Map (0.0, 0.0) on Primary Monitor
    int px = 0, py = 0, ax = 0, ay = 0;
    bool ok = mapper.mapNormalizedToVirtualDesktop(0.0, 0.0, 0, px, py, ax, ay);
    check(ok, "map (0,0) primary failed");
    check(px == 0 && py == 0, "px/py should be (0,0)");
    check(ax >= 0 && ay >= 0, "ax/ay should be >= 0");

    // Map (1.0, 1.0) on Primary Monitor
    ok = mapper.mapNormalizedToVirtualDesktop(1.0, 1.0, 0, px, py, ax, ay);
    check(ok, "map (1,1) primary failed");
    check(px == 1919 && py == 1079, "px/py should be (1919, 1079)");

    // Map (0.5, 0.5) on Secondary Monitor
    ok = mapper.mapNormalizedToVirtualDesktop(0.5, 0.5, 1, px, py, ax, ay);
    check(ok, "map (0.5,0.5) secondary failed");
    check(px == 1920 + 959 || px == 1920 + 960, "px should be mid-secondary");
    check(py == 539 || py == 540, "py should be mid-secondary");

    // Non-finite rejection
    ok = mapper.mapNormalizedToVirtualDesktop(std::nan(""), 0.5, 0, px, py, ax, ay);
    check(!ok, "should reject NaN coordinate");
    ok = mapper.mapNormalizedToVirtualDesktop(0.5, std::numeric_limits<double>::infinity(), 0, px, py, ax, ay);
    check(!ok, "should reject infinity coordinate");

    // Relative deltas
    int rdx = 0, rdy = 0;
    mapper.mapRelative(15.4, -7.8, rdx, rdy, 1.0);
    check(rdx == 15, "rdx mismatch");
    check(rdy == -8, "rdy mismatch");

    std::cout << "PASS: testCoordinateMapping" << std::endl;
}

void testInputValidator() {
    windroid::InputValidator validator;
    const std::string sid = "valid-session";
    const auto now = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());

    windroid::protocol::InputMessage out;

    // 1. Valid mouse move
    std::string validJson = "{\"v\":1,\"sid\":\"valid-session\",\"seq\":1,\"ts\":" +
        std::to_string(now) + ",\"type\":\"mouse_move\",\"x\":0.5,\"y\":0.5}";
    auto status = validator.validate(validJson, sid, windroid::InputValidator::ChannelType::Pointer, out, now);
    check(status == windroid::ValidationStatus::Ok, "valid mouse_move should pass");

    // 2. Reject unauthorized session
    status = validator.validate(validJson, "wrong-session", windroid::InputValidator::ChannelType::Pointer, out, now);
    check(status == windroid::ValidationStatus::UnauthorizedSession, "should reject wrong session");

    // 3. Reject duplicate/reordered sequence number
    status = validator.validate(validJson, sid, windroid::InputValidator::ChannelType::Pointer, out, now);
    check(status == windroid::ValidationStatus::DuplicateOrReorderedSequence, "should reject duplicate seq=1");

    // 4. Reject expired event
    std::string expiredJson = "{\"v\":1,\"sid\":\"valid-session\",\"seq\":2,\"ts\":" +
        std::to_string(now - 10000) + ",\"type\":\"mouse_move\",\"x\":0.5,\"y\":0.5}";
    status = validator.validate(expiredJson, sid, windroid::InputValidator::ChannelType::Pointer, out, now);
    check(status == windroid::ValidationStatus::ExpiredTimestamp, "should reject expired timestamp");

    // 5. Reject future event
    std::string futureJson = "{\"v\":1,\"sid\":\"valid-session\",\"seq\":3,\"ts\":" +
        std::to_string(now + 10000) + ",\"type\":\"mouse_move\",\"x\":0.5,\"y\":0.5}";
    status = validator.validate(futureJson, sid, windroid::InputValidator::ChannelType::Pointer, out, now);
    check(status == windroid::ValidationStatus::FutureTimestamp, "should reject future timestamp");

    // 6. Reject out-of-range coordinates
    std::string oobJson = "{\"v\":1,\"sid\":\"valid-session\",\"seq\":4,\"ts\":" +
        std::to_string(now) + ",\"type\":\"mouse_move\",\"x\":1.5,\"y\":0.5,\"rel\":false}";
    status = validator.validate(oobJson, sid, windroid::InputValidator::ChannelType::Pointer, out, now);
    check(status == windroid::ValidationStatus::InvalidCoordinates, "should reject x > 1.0");

    // 7. Reject unsupported button
    std::string badBtnJson = "{\"v\":1,\"sid\":\"valid-session\",\"seq\":10,\"ts\":" +
        std::to_string(now) + ",\"type\":\"mouse_button\",\"btn\":\"foo\",\"act\":\"click\",\"x\":0.5,\"y\":0.5}";
    status = validator.validate(badBtnJson, sid, windroid::InputValidator::ChannelType::Reliable, out, now);
    check(status == windroid::ValidationStatus::UnsupportedButton, "should reject unsupported button");

    // 8. Reject unsupported key code (0 or > 255)
    std::string badKeyJson = "{\"v\":1,\"sid\":\"valid-session\",\"seq\":11,\"ts\":" +
        std::to_string(now) + ",\"type\":\"key\",\"code\":999,\"act\":\"down\"}";
    status = validator.validate(badKeyJson, sid, windroid::InputValidator::ChannelType::Reliable, out, now);
    check(status == windroid::ValidationStatus::UnsupportedKey, "should reject key code > 255");

    // 9. Reject oversized text
    std::string hugeText(300, 'x');
    std::string bigTextJson = "{\"v\":1,\"sid\":\"valid-session\",\"seq\":12,\"ts\":" +
        std::to_string(now) + ",\"type\":\"text\",\"text\":\"" + hugeText + "\"}";
    status = validator.validate(bigTextJson, sid, windroid::InputValidator::ChannelType::Reliable, out, now);
    check(status == windroid::ValidationStatus::OversizedText, "should reject text > 256");

    // 10. Reject oversized payload > 16384 bytes
    std::string hugePayload(17000, ' ');
    status = validator.validate(hugePayload, sid, windroid::InputValidator::ChannelType::Reliable, out, now);
    check(status == windroid::ValidationStatus::OversizedPayload, "should reject payload > 16384 bytes");

    std::cout << "PASS: testInputValidator" << std::endl;
}

void testSessionAuthorizationAndRevocation() {
    windroid::InputSessionManager session;

    bool revoked_called = false;
    session.setRevocationCallback([&revoked_called]() {
        revoked_called = true;
    });

    session.setSession("session-1", "device-android");
    check(!session.isInputAuthorized("session-1"), "initially input must NOT be authorized");
    check(!session.isAuthorized(), "initially isAuthorized must be false");

    // Explicit authorization
    session.authorizeInput("session-1");
    check(session.isInputAuthorized("session-1"), "input should now be authorized");
    check(session.isAuthorized(), "isAuthorized should now be true");
    check(!session.isInputAuthorized("session-2"), "other sessions must not be authorized");

    // Explicit revocation
    session.revokeInput();
    check(!session.isInputAuthorized("session-1"), "input should be revoked");
    check(revoked_called, "revocation callback must be called");

    // New session starts unauthorized
    revoked_called = false;
    session.setSession("session-2", "device-android");
    check(!session.isInputAuthorized("session-2"), "new session must start unauthorized");
    check(!revoked_called, "setting same unauth session should not trigger revocation callback");

    std::cout << "PASS: testSessionAuthorizationAndRevocation" << std::endl;
}

void testHeldKeyAndButtonTracking() {
    windroid::MouseController mouse;
    windroid::KeyboardController keyboard;

    check(mouse.heldButtons() == 0, "initial held buttons must be 0");
    check(keyboard.heldKeys().empty(), "initial held keys must be empty");

    // When releaseAll() is called on empty state, it should be safe and idempotent
    mouse.releaseAll();
    keyboard.releaseAll();
    check(mouse.heldButtons() == 0, "held buttons still 0");
    check(keyboard.heldKeys().empty(), "held keys still empty");

    std::cout << "PASS: testHeldKeyAndButtonTracking" << std::endl;
}

void testInputControllerEndToEnd() {
    windroid::InputController controller;
    controller.mouseController().setSimulated(true);
    controller.keyboardController().setSimulated(true);
    const std::string sid = "auth-session";
    controller.sessionManager().setSession(sid, "test-device");

    const auto now = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());

    // 1. Try sending input while NOT authorized -> rejected
    std::string moveMsg = "{\"v\":1,\"sid\":\"auth-session\",\"seq\":1,\"ts\":" +
        std::to_string(now) + ",\"type\":\"mouse_move\",\"x\":0.5,\"y\":0.5}";
    bool ok = controller.handlePointerMessage(moveMsg);
    check(!ok, "unauthorized input must be rejected by controller");
    auto stats = controller.statistics();
    check(stats.events_rejected == 1, "rejected count must be 1");
    check(stats.events_injected == 0, "injected count must be 0");

    // 2. Control message (e.g. request_control) should be accepted even if not yet authorized!
    bool control_cb_called = false;
    controller.setControlCallback([&control_cb_called](const std::string&, windroid::protocol::ControlAction action) {
        if (action == windroid::protocol::ControlAction::RequestControl) {
            control_cb_called = true;
        }
    });

    std::string ctlMsg = "{\"v\":1,\"sid\":\"auth-session\",\"seq\":1,\"ts\":" +
        std::to_string(now) + ",\"type\":\"control\",\"act\":\"request_control\"}";
    ok = controller.handleReliableMessage(ctlMsg);
    check(ok, "control message must be accepted");
    check(control_cb_called, "control callback must be executed");

    // 3. Now authorize input
    controller.sessionManager().authorizeInput(sid);
    check(controller.sessionManager().isAuthorized(), "session must be authorized");

    // 4. Send pointer move -> accepted!
    std::string moveMsg2 = "{\"v\":1,\"sid\":\"auth-session\",\"seq\":2,\"ts\":" +
        std::to_string(now) + ",\"type\":\"mouse_move\",\"x\":0.5,\"y\":0.5}";
    ok = controller.handlePointerMessage(moveMsg2);
    check(ok, "authorized pointer move must be accepted");
    stats = controller.statistics();
    check(stats.mouse_moves == 1, "mouse_moves count must be 1");
    check(stats.events_injected == 2, "events_injected must be 2 (control + move)");

    // 5. Send reliable mouse click -> accepted!
    std::string clickMsg = "{\"v\":1,\"sid\":\"auth-session\",\"seq\":2,\"ts\":" +
        std::to_string(now) + ",\"type\":\"mouse_button\",\"btn\":\"left\",\"act\":\"click\",\"x\":0.5,\"y\":0.5}";
    ok = controller.handleReliableMessage(clickMsg);
    check(ok, "authorized mouse click must be accepted");
    stats = controller.statistics();
    check(stats.mouse_clicks == 1, "mouse_clicks count must be 1");

    // 6. Send text -> accepted!
    std::string textMsg = "{\"v\":1,\"sid\":\"auth-session\",\"seq\":3,\"ts\":" +
        std::to_string(now) + ",\"type\":\"text\",\"text\":\"test\"}";
    ok = controller.handleReliableMessage(textMsg);
    check(ok, "authorized text must be accepted");
    stats = controller.statistics();
    check(stats.text_events == 1, "text_events count must be 1");

    // 7. Revoke control -> subsequent inputs rejected!
    controller.sessionManager().revokeInput();
    std::string moveMsg3 = "{\"v\":1,\"sid\":\"auth-session\",\"seq\":3,\"ts\":" +
        std::to_string(now) + ",\"type\":\"mouse_move\",\"x\":0.6,\"y\":0.6}";
    ok = controller.handlePointerMessage(moveMsg3);
    check(!ok, "revoked input must be rejected");

    std::cout << "PASS: testInputControllerEndToEnd" << std::endl;
}

} // namespace

int main() {
    std::cout << "Running Phase 4 Input Tests..." << std::endl;
    testProtocolSerialization();
    testCoordinateMapping();
    testInputValidator();
    testSessionAuthorizationAndRevocation();
    testHeldKeyAndButtonTracking();
    testInputControllerEndToEnd();
    std::cout << "ALL PHASE 4 INPUT UNIT TESTS PASSED!" << std::endl;
    return 0;
}
