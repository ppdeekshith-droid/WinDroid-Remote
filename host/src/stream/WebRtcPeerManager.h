#pragma once

#include "DesktopVideoSource.h"
#include "StreamStatistics.h"
#include "input/InputController.h"
#include <rtc_data_channel.h>
#include <rtc_peerconnection.h>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace windroid {
class WebRtcPeerManager final : public std::enable_shared_from_this<WebRtcPeerManager> {
public:
    struct IceServerConfig {
        std::string uri;
        std::string username;
        std::string password;
    };

    struct Callbacks {
        std::function<void(const std::string& sdp)> answer;
        std::function<void(const std::string& candidate, const std::string& mid, int mline)> ice_candidate;
        std::function<void(libwebrtc::RTCPeerConnectionState)> peer_state;
    };

    WebRtcPeerManager();
    ~WebRtcPeerManager();
    WebRtcPeerManager(const WebRtcPeerManager&) = delete;
    WebRtcPeerManager& operator=(const WebRtcPeerManager&) = delete;

    void setInputController(std::shared_ptr<InputController> controller);
    void start(Callbacks callbacks, const std::vector<IceServerConfig>& ice_servers = {});
    void acceptOffer(const std::string& sdp);
    void addIceCandidate(const std::string& candidate, const std::string& mid, int mline);
    void publish(const CpuFrame& frame, std::uint32_t max_width = 1280, std::uint32_t max_height = 720);
    bool sendReliable(const std::string& text);
    StreamStatistics::Snapshot statistics() const noexcept;
    void close() noexcept;

    void registerDataChannel(libwebrtc::scoped_refptr<libwebrtc::RTCDataChannel> channel);
    void onDataChannelMessage(const std::string& label, std::string_view message);

private:
    class Observer;
    class DataChannelObserverImpl;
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

    std::shared_ptr<InputController> input_controller_;
    libwebrtc::scoped_refptr<libwebrtc::RTCDataChannel> reliable_channel_;
    libwebrtc::scoped_refptr<libwebrtc::RTCDataChannel> pointer_channel_;
    std::unique_ptr<DataChannelObserverImpl> reliable_observer_;
    std::unique_ptr<DataChannelObserverImpl> pointer_observer_;
    std::chrono::steady_clock::time_point last_publish_time_{};
};
} // namespace windroid
