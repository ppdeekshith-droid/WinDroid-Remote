#include "DesktopVideoSource.h"
#include <stdexcept>

namespace windroid {
DesktopVideoSource::DesktopVideoSource(libwebrtc::scoped_refptr<libwebrtc::RTCVideoSource> source)
    : source_(std::move(source)) {}

std::unique_ptr<DesktopVideoSource> DesktopVideoSource::create(
    libwebrtc::scoped_refptr<libwebrtc::RTCPeerConnectionFactory> factory) {
    if (!factory) throw std::invalid_argument("WebRTC factory is required");
    auto constraints = libwebrtc::RTCMediaConstraints::Create();
    auto source = factory->CreateCustomVideoSource("windroid-desktop", constraints);
    if (!source || source->GetSourceType() != libwebrtc::RTCVideoSource::SourceType::kCustom)
        throw std::runtime_error("WebRTC custom video source could not be created");
    auto result = std::unique_ptr<DesktopVideoSource>(new DesktopVideoSource(source));
    result->track_ = factory->CreateVideoTrack(source, "windroid-desktop-video");
    if (!result->track_) throw std::runtime_error("WebRTC video track could not be created");
    result->track_->set_enabled(true);
    return result;
}

void DesktopVideoSource::publish(const CpuFrame& frame, std::uint32_t max_width, std::uint32_t max_height) {
    auto adapted = CapturedFrameAdapter::adapt(frame, max_width, max_height);
    std::lock_guard guard(mutex_);
    if (source_) source_->OnCapturedFrame(std::move(adapted));
}

libwebrtc::scoped_refptr<libwebrtc::RTCVideoTrack> DesktopVideoSource::track() const {
    std::lock_guard guard(mutex_);
    return track_;
}
} // namespace windroid
