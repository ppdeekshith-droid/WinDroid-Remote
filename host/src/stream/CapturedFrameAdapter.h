#pragma once

#include "graphics/D3D11Device.h"
#include <rtc_video_frame.h>

namespace windroid {
class CapturedFrameAdapter final {
public:
    static libwebrtc::scoped_refptr<libwebrtc::RTCVideoFrame> adapt(
        const CpuFrame& frame, std::uint32_t maximum_width = 1280, std::uint32_t maximum_height = 720);
};
} // namespace windroid
