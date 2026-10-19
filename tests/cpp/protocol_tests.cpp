#include "protocol.h"

#include <cstring>
#include <iostream>

int main() {
    using namespace windroid::protocol;
    int failures = 0;
    const auto check = [&failures](bool condition, const char* message) {
        if (!condition) { std::cerr << message << '\n'; ++failures; }
    };
    check(kProtocolVersion == 1, "protocol version");
    check(std::strcmp(message_type_name(MessageType::Hello), "hello") == 0, "hello name");
    check(std::strcmp(message_type_name(MessageType::InputEvent), "input_event") == 0, "input name");
    Hello hello;
    hello.device_id = "test-device";
    check(hello.protocol_version == kProtocolVersion, "default version");
    check(hello.device_id == "test-device", "device identity");
    return failures == 0 ? 0 : 1;
}
