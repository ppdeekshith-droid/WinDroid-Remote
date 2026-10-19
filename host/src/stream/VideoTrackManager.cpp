#include "VideoTrackManager.h"
#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <vector>
#include <rtc_rtp_parameters.h>
#include <rtc_rtp_transceiver.h>

namespace windroid {
void VideoTrackManager::addH264Track(
    const libwebrtc::scoped_refptr<libwebrtc::RTCPeerConnectionFactory>& factory,
    const std::unique_ptr<DesktopVideoSource>& source,
    const libwebrtc::scoped_refptr<libwebrtc::RTCPeerConnection>& peer) {
    if (!factory || !source || !peer) throw std::invalid_argument("Factory, source and peer are required");
    auto codecs = factory->GetRtpSenderCapabilities(libwebrtc::RTCMediaType::VIDEO);
    if (!codecs) throw std::runtime_error("WebRTC video sender capabilities are unavailable");
    std::vector<libwebrtc::scoped_refptr<libwebrtc::RTCRtpCodecCapability>> h264;
    const auto capabilities = codecs->codecs();
    for (std::size_t i = 0; i < capabilities.size(); ++i) {
        auto codec = capabilities[i];
        auto mime = codec->mime_type().std_string();
        std::transform(mime.begin(), mime.end(), mime.begin(), [](unsigned char ch) {
            return static_cast<char>(std::tolower(ch));
        });
        if (mime.find("video/h264") != std::string::npos) h264.push_back(codec);
    }
    if (h264.empty()) throw std::runtime_error("This Windows WebRTC build has no H.264 sender codec");
    libwebrtc::vector<libwebrtc::scoped_refptr<libwebrtc::RTCRtpCodecCapability>> codec_preferences(h264);
    auto transceiver = peer->AddTransceiver(source->track());
    if (!transceiver) throw std::runtime_error("WebRTC video transceiver creation failed");
    transceiver->SetDirectionWithError(libwebrtc::RTCRtpTransceiverDirection::kSendOnly);
    transceiver->SetCodecPreferences(std::move(codec_preferences));
}
} // namespace windroid
