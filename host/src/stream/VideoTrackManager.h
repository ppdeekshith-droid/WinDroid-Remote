#pragma once

#include "DesktopVideoSource.h"
#include <rtc_peerconnection.h>

namespace windroid {
class VideoTrackManager final {
public:
    static void addH264Track(
        const libwebrtc::scoped_refptr<libwebrtc::RTCPeerConnectionFactory>& factory,
        const std::unique_ptr<DesktopVideoSource>& source,
        const libwebrtc::scoped_refptr<libwebrtc::RTCPeerConnection>& peer);
};
} // namespace windroid
