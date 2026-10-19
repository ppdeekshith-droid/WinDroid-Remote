#include <libwebrtc.h>
#include <rtc_mediaconstraints.h>

#include <cstdio>

int main() {
    std::fprintf(stderr, "Initializing libwebrtc\n");
    if (!libwebrtc::LibWebRTC::Initialize()) {
        std::fprintf(stderr, "libwebrtc initialization failed\n");
        return 1;
    }
    std::fprintf(stderr, "Creating peer connection factory\n");

    {
        auto factory = libwebrtc::LibWebRTC::CreateRTCPeerConnectionFactory();
        if (!factory) {
            std::fprintf(stderr, "libwebrtc peer connection factory creation failed\n");
            libwebrtc::LibWebRTC::Terminate();
            return 1;
        }
        if (!factory->Initialize()) {
            std::fprintf(stderr, "libwebrtc factory initialization failed\n");
            factory = nullptr;
            libwebrtc::LibWebRTC::Terminate();
            return 1;
        }
        std::fprintf(stderr, "Creating custom video source\n");

        auto constraints = libwebrtc::RTCMediaConstraints::Create();
        auto source = factory->CreateCustomVideoSource("windroid-smoke", constraints);
        if (!source || source->GetSourceType() != libwebrtc::RTCVideoSource::SourceType::kCustom) {
            std::fprintf(stderr, "libwebrtc custom video source creation failed\n");
            source = nullptr;
            constraints = nullptr;
            factory = nullptr;
            libwebrtc::LibWebRTC::Terminate();
            return 1;
        }
        std::fprintf(stderr, "Custom video source ready\n");
    }

    std::fprintf(stderr, "Terminating libwebrtc\n");
    libwebrtc::LibWebRTC::Terminate();
    std::fprintf(stderr, "libwebrtc smoke passed\n");
    return 0;
}
