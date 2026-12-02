#pragma once

#include "CapturedFrameAdapter.h"
#include <rtc_peerconnection_factory.h>
#include <rtc_video_source.h>
#include <rtc_video_track.h>
#include <mutex>

namespace windroid {
class DesktopVideoSource final {
public:
    static std::unique_ptr<DesktopVideoSource> create(
        libwebrtc::scoped_refptr<libwebrtc::RTCPeerConnectionFactory> factory);
    void publish(const CpuFrame& frame, std::uint32_t max_width = 1280, std::uint32_t max_height = 720);
    libwebrtc::scoped_refptr<libwebrtc::RTCVideoTrack> track() const;
private:
    explicit DesktopVideoSource(libwebrtc::scoped_refptr<libwebrtc::RTCVideoSource> source);
    libwebrtc::scoped_refptr<libwebrtc::RTCVideoSource> source_;
    libwebrtc::scoped_refptr<libwebrtc::RTCVideoTrack> track_;
    mutable std::mutex mutex_;
};
} // namespace windroid
