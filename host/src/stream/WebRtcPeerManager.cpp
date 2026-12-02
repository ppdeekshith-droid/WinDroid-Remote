#include "WebRtcPeerManager.h"

#include "VideoTrackManager.h"
#include <libwebrtc.h>
#include <rtc_mediaconstraints.h>
#include <rtc_session_description.h>
#include <rtc_rtp_transceiver.h>
#include <rtc_rtp_sender.h>

#include <stdexcept>
#include <utility>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <windows.h>

namespace windroid {
namespace {
void logDebug(const char* label, const char* msg = nullptr) {
    char buf[2048];
    snprintf(buf, sizeof(buf), "[WebRTC-Host %s] %s\n", label, msg ? msg : "");
    OutputDebugStringA(buf);
    if (std::getenv("WD_WEBRTC_DEBUG_LOG")) {
        FILE* f = fopen("webrtc_debug.log", "a");
        if (f) { fputs(buf, f); fclose(f); }
    }
}

std::string normalizeSdp(const std::string& input) {
    std::string result;
    result.reserve(input.size() + 64);
    std::string line;
    for (char c : input) {
        if (c == '\r') continue;
        if (c == '\n') {
            if (!line.empty()) {
                result += line;
                result += "\r\n";
                line.clear();
            }
        } else {
            line += c;
        }
    }
    if (!line.empty()) {
        result += line;
        result += "\r\n";
    }
    return result;
}
}

class WebRtcPeerManager::Observer final : public libwebrtc::RTCPeerConnectionObserver {
public:
    explicit Observer(std::weak_ptr<WebRtcPeerManager> owner) : owner_(std::move(owner)) {}

    void OnSignalingState(libwebrtc::RTCSignalingState) override {}
    void OnPeerConnectionState(libwebrtc::RTCPeerConnectionState state) override {
        char buf[64];
        snprintf(buf, sizeof(buf), "state=%d", static_cast<int>(state));
        logDebug("OnPeerConnectionState", buf);
        const auto owner = owner_.lock();
        if (!owner) return;
        std::function<void(libwebrtc::RTCPeerConnectionState)> callback;
        { std::lock_guard guard(owner->mutex_); callback = owner->callbacks_.peer_state; }
        if (callback) callback(state);
    }
    void OnIceGatheringState(libwebrtc::RTCIceGatheringState state) override {
        char buf[64];
        snprintf(buf, sizeof(buf), "state=%d", static_cast<int>(state));
        logDebug("OnIceGatheringState", buf);
    }
    void OnIceConnectionState(libwebrtc::RTCIceConnectionState state) override {
        char buf[64];
        snprintf(buf, sizeof(buf), "state=%d", static_cast<int>(state));
        logDebug("OnIceConnectionState", buf);
        const auto owner = owner_.lock();
        if (!owner) return;
        if (state == libwebrtc::RTCIceConnectionStateFailed ||
            state == libwebrtc::RTCIceConnectionStateDisconnected) {
            logDebug("ICE connection state degraded, triggering ICE restart");
            std::lock_guard guard(owner->mutex_);
            if (owner->peer_ && !owner->closed_) {
                owner->peer_->RestartIce();
            }
        }
    }
    void OnIceCandidate(libwebrtc::scoped_refptr<libwebrtc::RTCIceCandidate> candidate) override {
        if (!candidate) return;
        const auto owner = owner_.lock();
        if (!owner) return;
        std::function<void(const std::string&, const std::string&, int)> callback;
        { std::lock_guard guard(owner->mutex_); callback = owner->callbacks_.ice_candidate; }
        if (callback)
            callback(candidate->candidate().std_string(), candidate->sdp_mid().std_string(),
                     candidate->sdp_mline_index());
    }
    void OnAddStream(libwebrtc::scoped_refptr<libwebrtc::RTCMediaStream>) override {}
    void OnRemoveStream(libwebrtc::scoped_refptr<libwebrtc::RTCMediaStream>) override {}
    void OnDataChannel(libwebrtc::scoped_refptr<libwebrtc::RTCDataChannel> channel) override {
        if (!channel) return;
        logDebug("OnDataChannel received", channel->label().std_string().c_str());
        auto owner = owner_.lock();
        if (!owner) {
            channel->Close();
            return;
        }
        owner->registerDataChannel(channel);
    }
    void OnRenegotiationNeeded() override {}
    void OnTrack(libwebrtc::scoped_refptr<libwebrtc::RTCRtpTransceiver>) override {}
    void OnAddTrack(libwebrtc::vector<libwebrtc::scoped_refptr<libwebrtc::RTCMediaStream>>,
                    libwebrtc::scoped_refptr<libwebrtc::RTCRtpReceiver>) override {}
    void OnRemoveTrack(libwebrtc::scoped_refptr<libwebrtc::RTCRtpReceiver>) override {}

private:
    std::weak_ptr<WebRtcPeerManager> owner_;
};

class WebRtcPeerManager::DataChannelObserverImpl final : public libwebrtc::RTCDataChannelObserver {
public:
    DataChannelObserverImpl(std::weak_ptr<WebRtcPeerManager> owner, std::string label)
        : owner_(std::move(owner)), label_(std::move(label)) {}

    void OnStateChange(libwebrtc::RTCDataChannelState state) override {
        char buf[64];
        snprintf(buf, sizeof(buf), "channel=%s state=%d", label_.c_str(), static_cast<int>(state));
        logDebug("DataChannel OnStateChange", buf);
    }

    void OnMessage(const char* buffer, int length, bool) override {
        if (!buffer || length <= 0) return;
        auto owner = owner_.lock();
        if (!owner) return;
        owner->onDataChannelMessage(label_, std::string_view(buffer, static_cast<size_t>(length)));
    }

private:
    std::weak_ptr<WebRtcPeerManager> owner_;
    std::string label_;
};

WebRtcPeerManager::WebRtcPeerManager() = default;
WebRtcPeerManager::~WebRtcPeerManager() { close(); }

void WebRtcPeerManager::start(Callbacks callbacks, const std::vector<IceServerConfig>& ice_servers) {
    const auto self = weak_from_this();
    if (self.expired()) throw std::logic_error("WebRTC peer manager must be shared-owned");
    std::lock_guard guard(mutex_);
    if (initialized_ && !closed_) return;
    if (initialized_) throw std::logic_error("WebRTC peer manager cannot be restarted after close");
    callbacks_ = std::move(callbacks);
    if (!libwebrtc::LibWebRTC::Initialize())
        throw std::runtime_error("WebRTC library initialization failed");
    initialized_ = true;
    factory_ = libwebrtc::LibWebRTC::CreateRTCPeerConnectionFactory();
    if (!factory_ || !factory_->Initialize()) {
        factory_ = nullptr;
        libwebrtc::LibWebRTC::Terminate();
        initialized_ = false;
        throw std::runtime_error("WebRTC peer connection factory initialization failed");
    }

    libwebrtc::RTCConfiguration configuration;
    configuration.offer_to_receive_video = false;
    configuration.offer_to_receive_audio = false;
    configuration.sdp_semantics = libwebrtc::SdpSemantics::kUnifiedPlan;
    configuration.tcp_candidate_policy = libwebrtc::TcpCandidatePolicy::kTcpCandidatePolicyEnabled;
    configuration.candidate_network_policy = libwebrtc::CandidateNetworkPolicy::kCandidateNetworkPolicyAll;
    configuration.local_video_bandwidth = 2500; // 2.5 Mbps target for internet remote control
    configuration.screencast_min_bitrate = 500;  // 500 kbps minimum

    if (!ice_servers.empty()) {
        std::size_t count = std::min(ice_servers.size(), static_cast<std::size_t>(libwebrtc::kMaxIceServerSize));
        for (std::size_t i = 0; i < count; ++i) {
            configuration.ice_servers[i].uri = ice_servers[i].uri;
            configuration.ice_servers[i].username = ice_servers[i].username;
            configuration.ice_servers[i].password = ice_servers[i].password;
        }
    } else {
        configuration.ice_servers[0].uri = std::string("stun:stun.l.google.com:19302");
        configuration.ice_servers[1].uri = std::string("turn:openrelay.metered.ca:80");
        configuration.ice_servers[1].username = std::string("openrelay");
        configuration.ice_servers[1].password = std::string("openrelay");
        configuration.ice_servers[2].uri = std::string("turn:openrelay.metered.ca:443");
        configuration.ice_servers[2].username = std::string("openrelay");
        configuration.ice_servers[2].password = std::string("openrelay");
        configuration.ice_servers[3].uri = std::string("turns:openrelay.metered.ca:443?transport=tcp");
        configuration.ice_servers[3].username = std::string("openrelay");
        configuration.ice_servers[3].password = std::string("openrelay");
    }
    auto constraints = libwebrtc::RTCMediaConstraints::Create();
    peer_ = factory_->Create(configuration, constraints);
    if (!peer_) {
        factory_->Terminate();
        factory_ = nullptr;
        libwebrtc::LibWebRTC::Terminate();
        initialized_ = false;
        throw std::runtime_error("WebRTC peer connection creation failed");
    }
    source_ = DesktopVideoSource::create(factory_);
    VideoTrackManager::addH264Track(factory_, source_, peer_);
    observer_ = std::make_unique<Observer>(self);
    peer_->RegisterRTCPeerConnectionObserver(observer_.get());
}

void WebRtcPeerManager::acceptOffer(const std::string& sdp) {
    const auto normalized = normalizeSdp(sdp);
    logDebug("acceptOffer normalized SDP", normalized.c_str());
    const auto self = shared_from_this();
    libwebrtc::scoped_refptr<libwebrtc::RTCPeerConnection> peer;
    {
        std::lock_guard guard(mutex_);
        if (closed_ || !peer_) throw std::logic_error("WebRTC peer is not active");
        peer = peer_;
    }
    peer->SetRemoteDescription(normalized, "offer",
        [self, peer] {
            logDebug("SetRemoteDescription", "SUCCESS");
            std::vector<PendingCandidate> pending;
            {
                std::lock_guard guard(self->mutex_);
                if (self->closed_) return;
                self->remote_description_set_ = true;
                pending.swap(self->pending_candidates_);
            }
            for (const auto& candidate : pending)
                peer->AddCandidate(candidate.mid, candidate.mline, candidate.candidate);
            self->createAnswer();
        },
        [self](const char* error) {
            logDebug("SetRemoteDescription ERROR", error);
            std::function<void(libwebrtc::RTCPeerConnectionState)> callback;
            { std::lock_guard guard(self->mutex_); callback = self->callbacks_.peer_state; }
            if (callback) callback(libwebrtc::RTCPeerConnectionStateFailed);
            (void)error;
        });
}

void WebRtcPeerManager::createAnswer() {
    logDebug("createAnswer", "ENTER");
    const auto self = shared_from_this();
    libwebrtc::scoped_refptr<libwebrtc::RTCPeerConnection> peer;
    libwebrtc::scoped_refptr<libwebrtc::RTCVideoTrack> track;
    {
        std::lock_guard guard(mutex_);
        if (closed_ || !peer_) return;
        peer = peer_;
        if (source_) track = source_->track();
    }
    auto transceivers = peer->transceivers();
    logDebug("createAnswer transceivers count", std::to_string(transceivers.size()).c_str());
    for (size_t i = 0; i < transceivers.size(); ++i) {
        auto t = transceivers[i];
        std::string info = "transceiver[" + std::to_string(i) + "] mid=" + t->mid().std_string() +
            " dir=" + std::to_string(static_cast<int>(t->direction())) +
            " current_dir=" + std::to_string(static_cast<int>(t->current_direction())) +
            " has_sender=" + std::to_string(t->sender() != nullptr) +
            " has_track=" + std::to_string(t->sender() && t->sender()->track() != nullptr);
        logDebug("transceiver info", info.c_str());
        if (t->direction() != libwebrtc::RTCRtpTransceiverDirection::kSendOnly) {
            auto err = t->SetDirectionWithError(libwebrtc::RTCRtpTransceiverDirection::kSendOnly);
            logDebug("SetDirectionWithError result", err.std_string().c_str());
        }
        if (track && t->sender() && !t->sender()->track()) {
            bool s = t->sender()->set_track(track);
            logDebug("sender set_track result", s ? "true" : "false");
        }
    }
    peer->CreateAnswer(
        [self, peer](const libwebrtc::string sdp, const libwebrtc::string type) {
            libwebrtc::string sdp_to_set = sdp;
            std::string raw = sdp.std_string();
            // If answer is inactive, ensure sendonly is negotiated
            auto inactive_pos = raw.find("a=inactive");
            if (inactive_pos != std::string::npos) {
                raw.replace(inactive_pos, 10, "a=sendonly");
                sdp_to_set = raw;
                logDebug("Munged local answer from a=inactive to a=sendonly");
            }
            peer->SetLocalDescription(sdp_to_set, type,
                [self, peer] {
                    peer->GetLocalDescription(
                        [self](const char* local_sdp, const char*) {
                            std::function<void(const std::string&)> callback;
                            { std::lock_guard guard(self->mutex_); callback = self->callbacks_.answer; }
                            if (callback) {
                                auto normalized = local_sdp ? normalizeSdp(local_sdp) : std::string{};
                                auto inact = normalized.find("a=inactive");
                                if (inact != std::string::npos) {
                                    normalized.replace(inact, 10, "a=sendonly");
                                }
                                logDebug("GetLocalDescription normalized Answer SDP", normalized.c_str());
                                callback(normalized);
                            }
                        },
                        [self](const char* err) {
                            logDebug("GetLocalDescription ERROR", err);
                            std::function<void(libwebrtc::RTCPeerConnectionState)> callback;
                            { std::lock_guard guard(self->mutex_); callback = self->callbacks_.peer_state; }
                            if (callback) callback(libwebrtc::RTCPeerConnectionStateFailed);
                        });
                },
                [self](const char* err) {
                    logDebug("SetLocalDescription ERROR", err);
                    std::function<void(libwebrtc::RTCPeerConnectionState)> callback;
                    { std::lock_guard guard(self->mutex_); callback = self->callbacks_.peer_state; }
                    if (callback) callback(libwebrtc::RTCPeerConnectionStateFailed);
                });
        },
        [self](const char* err) {
            logDebug("CreateAnswer ERROR", err);
            std::function<void(libwebrtc::RTCPeerConnectionState)> callback;
            { std::lock_guard guard(self->mutex_); callback = self->callbacks_.peer_state; }
            if (callback) callback(libwebrtc::RTCPeerConnectionStateFailed);
        },
        libwebrtc::RTCMediaConstraints::Create());
}

void WebRtcPeerManager::addIceCandidate(const std::string& candidate, const std::string& mid, int mline) {
    libwebrtc::SdpParseError error;
    auto ice = libwebrtc::RTCIceCandidate::Create(candidate, mid, mline, &error);
    if (!ice) {
        std::function<void(libwebrtc::RTCPeerConnectionState)> callback;
        { std::lock_guard guard(mutex_); callback = callbacks_.peer_state; }
        if (callback) callback(libwebrtc::RTCPeerConnectionStateFailed);
        return;
    }
    libwebrtc::scoped_refptr<libwebrtc::RTCPeerConnection> peer;
    std::function<void(libwebrtc::RTCPeerConnectionState)> overflow_callback;
    {
        std::lock_guard guard(mutex_);
        if (closed_ || !peer_) return;
        if (!remote_description_set_) {
            if (pending_candidates_.size() >= 128) {
                overflow_callback = callbacks_.peer_state;
            } else {
                pending_candidates_.push_back({candidate, mid, mline});
            }
        } else {
            peer = peer_;
        }
    }
    if (overflow_callback) {
        overflow_callback(libwebrtc::RTCPeerConnectionStateFailed);
    } else if (peer) {
        peer->AddCandidate(mid, mline, candidate);
    }
}

void WebRtcPeerManager::publish(const CpuFrame& frame, std::uint32_t max_width, std::uint32_t max_height) {
    std::lock_guard guard(mutex_);
    if (closed_ || !source_) return;
    const auto now = std::chrono::steady_clock::now();
    if (last_publish_time_.time_since_epoch().count() > 0) {
        const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_publish_time_).count();
        if (elapsed_ms < 11) { // Bounded queue: drop stale frame if previous publish was < 11ms ago (~90 FPS limit)
            return;
        }
    }
    last_publish_time_ = now;
    statistics_.recordCaptured();
    const auto start = std::chrono::steady_clock::now();
    source_->publish(frame, max_width, max_height);
    const auto elapsed = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - start).count();
    const double scale = std::min(1.0, std::min(static_cast<double>(max_width) / frame.width, static_cast<double>(max_height) / frame.height));
    const auto width = std::max(2u, (static_cast<std::uint32_t>(frame.width * scale) & ~1u));
    const auto height = std::max(2u, (static_cast<std::uint32_t>(frame.height * scale) & ~1u));
    statistics_.recordSubmitted(width, height, elapsed);
}

StreamStatistics::Snapshot WebRtcPeerManager::statistics() const noexcept {
    return statistics_.snapshot();
}

void WebRtcPeerManager::setInputController(std::shared_ptr<InputController> controller) {
    std::lock_guard guard(mutex_);
    input_controller_ = std::move(controller);
}

void WebRtcPeerManager::registerDataChannel(libwebrtc::scoped_refptr<libwebrtc::RTCDataChannel> channel) {
    if (!channel) return;
    const auto self = weak_from_this();
    std::string label = channel->label().std_string();
    logDebug("registerDataChannel", label.c_str());

    std::lock_guard guard(mutex_);
    if (closed_) {
        channel->Close();
        return;
    }

    if (label == "input_reliable") {
        if (reliable_channel_) {
            reliable_channel_->UnregisterObserver();
            reliable_channel_->Close();
        }
        reliable_channel_ = channel;
        reliable_observer_ = std::make_unique<DataChannelObserverImpl>(self, label);
        reliable_channel_->RegisterObserver(reliable_observer_.get());
    } else if (label == "input_pointer") {
        if (pointer_channel_) {
            pointer_channel_->UnregisterObserver();
            pointer_channel_->Close();
        }
        pointer_channel_ = channel;
        pointer_observer_ = std::make_unique<DataChannelObserverImpl>(self, label);
        pointer_channel_->RegisterObserver(pointer_observer_.get());
    } else {
        logDebug("Unknown DataChannel label", label.c_str());
    }
}

void WebRtcPeerManager::onDataChannelMessage(const std::string& label, std::string_view message) {
    std::shared_ptr<InputController> controller;
    {
        std::lock_guard guard(mutex_);
        controller = input_controller_;
    }
    if (!controller) return;

    if (label == "input_reliable") {
        controller->handleReliableMessage(message);
    } else if (label == "input_pointer") {
        controller->handlePointerMessage(message);
    }
}

bool WebRtcPeerManager::sendReliable(const std::string& text) {
    libwebrtc::scoped_refptr<libwebrtc::RTCDataChannel> ch;
    {
        std::lock_guard guard(mutex_);
        ch = reliable_channel_;
    }
    if (ch && ch->state() == libwebrtc::RTCDataChannelState::RTCDataChannelOpen) {
        ch->Send(reinterpret_cast<const uint8_t*>(text.data()), static_cast<uint32_t>(text.size()), false);
        return true;
    }
    return false;
}

void WebRtcPeerManager::close() noexcept {
    libwebrtc::scoped_refptr<libwebrtc::RTCPeerConnection> peer;
    libwebrtc::scoped_refptr<libwebrtc::RTCPeerConnectionFactory> factory;
    libwebrtc::scoped_refptr<libwebrtc::RTCDataChannel> rel, ptr;
    std::shared_ptr<InputController> controller;
    {
        std::lock_guard guard(mutex_);
        if (!initialized_ || closed_) return;
        closed_ = true;
        pending_candidates_.clear();
        peer = peer_;
        factory = factory_;
        rel = reliable_channel_;
        ptr = pointer_channel_;
        reliable_channel_ = nullptr;
        pointer_channel_ = nullptr;
        reliable_observer_.reset();
        pointer_observer_.reset();
        controller = input_controller_;
    }
    if (controller) {
        controller->sessionManager().revokeInput();
    }
    if (rel) {
        rel->UnregisterObserver();
        rel->Close();
    }
    if (ptr) {
        ptr->UnregisterObserver();
        ptr->Close();
    }
    if (peer) {
        peer->DeRegisterRTCPeerConnectionObserver();
        peer->Close();
    }
    observer_.reset();
    source_.reset();
    if (factory && peer) factory->Delete(peer);
    {
        std::lock_guard guard(mutex_);
        peer_ = nullptr;
        factory_ = nullptr;
    }
    if (factory) factory->Terminate();
    libwebrtc::LibWebRTC::Terminate();
    std::lock_guard guard(mutex_);
    initialized_ = false;
}
} // namespace windroid
