#pragma once

#include "DesktopVideoSource.h"
#include "StreamStatistics.h"
#include <rtc_peerconnection.h>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace windroid {
class WebRtcPeerManager final : public std::enable_shared_from_this<WebRtcPeerManager> {
public:
    struct Callbacks {
        std::function<void(const std::string& sdp)> answer;
        std::function<void(const std::string& candidate, const std::string& mid, int mline)> ice_candidate;
        std::function<void(libwebrtc::RTCPeerConnectionState)> peer_state;
    };

    WebRtcPeerManager();
    ~WebRtcPeerManager();
    WebRtcPeerManager(const WebRtcPeerManager&) = delete;
    WebRtcPeerManager& operator=(const WebRtcPeerManager&) = delete;

    void start(Callbacks callbacks);
    void acceptOffer(const std::string& sdp);
    void addIceCandidate(const std::string& candidate, const std::string& mid, int mline);
    void publish(const CpuFrame& frame);
    StreamStatistics::Snapshot statistics() const noexcept;
    void close() noexcept;

private:
    class Observer;
    struct PendingCandidate {
        std::string candidate;
        std::string mid;
        int mline{};
    };
    void createAnswer();
    mutable std::mutex mutex_;
    bool initialized_{};
    bool closed_{};
    bool remote_description_set_{};
    Callbacks callbacks_;
    std::vector<PendingCandidate> pending_candidates_;
    libwebrtc::scoped_refptr<libwebrtc::RTCPeerConnectionFactory> factory_;
    libwebrtc::scoped_refptr<libwebrtc::RTCPeerConnection> peer_;
    std::unique_ptr<DesktopVideoSource> source_;
    std::unique_ptr<Observer> observer_;
    StreamStatistics statistics_;
};
} // namespace windroid
