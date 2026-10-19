#include "WebRtcPeerManager.h"

#include "VideoTrackManager.h"
#include <libwebrtc.h>
#include <rtc_mediaconstraints.h>
#include <rtc_session_description.h>

#include <stdexcept>
#include <utility>

namespace windroid {
class WebRtcPeerManager::Observer final : public libwebrtc::RTCPeerConnectionObserver {
public:
    explicit Observer(std::weak_ptr<WebRtcPeerManager> owner) : owner_(std::move(owner)) {}

    void OnSignalingState(libwebrtc::RTCSignalingState) override {}
    void OnPeerConnectionState(libwebrtc::RTCPeerConnectionState state) override {
        const auto owner = owner_.lock();
        if (!owner) return;
        std::function<void(libwebrtc::RTCPeerConnectionState)> callback;
        { std::lock_guard guard(owner->mutex_); callback = owner->callbacks_.peer_state; }
        if (callback) callback(state);
    }
    void OnIceGatheringState(libwebrtc::RTCIceGatheringState) override {}
    void OnIceConnectionState(libwebrtc::RTCIceConnectionState) override {}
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
        if (channel) channel->Close();
    }
    void OnRenegotiationNeeded() override {}
    void OnTrack(libwebrtc::scoped_refptr<libwebrtc::RTCRtpTransceiver>) override {}
    void OnAddTrack(libwebrtc::vector<libwebrtc::scoped_refptr<libwebrtc::RTCMediaStream>>,
                    libwebrtc::scoped_refptr<libwebrtc::RTCRtpReceiver>) override {}
    void OnRemoveTrack(libwebrtc::scoped_refptr<libwebrtc::RTCRtpReceiver>) override {}

private:
    std::weak_ptr<WebRtcPeerManager> owner_;
};

WebRtcPeerManager::WebRtcPeerManager() = default;
WebRtcPeerManager::~WebRtcPeerManager() { close(); }

void WebRtcPeerManager::start(Callbacks callbacks) {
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
    const auto self = shared_from_this();
    libwebrtc::scoped_refptr<libwebrtc::RTCPeerConnection> peer;
    {
        std::lock_guard guard(mutex_);
        if (closed_ || !peer_) throw std::logic_error("WebRTC peer is not active");
        peer = peer_;
    }
    peer->SetRemoteDescription(sdp, "offer",
        [self, peer] {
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
            std::function<void(libwebrtc::RTCPeerConnectionState)> callback;
            { std::lock_guard guard(self->mutex_); callback = self->callbacks_.peer_state; }
            if (callback) callback(libwebrtc::RTCPeerConnectionStateFailed);
            (void)error;
        });
}

void WebRtcPeerManager::createAnswer() {
    const auto self = shared_from_this();
    libwebrtc::scoped_refptr<libwebrtc::RTCPeerConnection> peer;
    {
        std::lock_guard guard(mutex_);
        if (closed_ || !peer_) return;
        peer = peer_;
    }
    peer->CreateAnswer(
        [self, peer](const libwebrtc::string sdp, const libwebrtc::string type) {
            peer->SetLocalDescription(sdp, type,
                [self, peer] {
                    peer->GetLocalDescription(
                        [self](const char* local_sdp, const char*) {
                            std::function<void(const std::string&)> callback;
                            { std::lock_guard guard(self->mutex_); callback = self->callbacks_.answer; }
                            if (callback) callback(local_sdp ? std::string(local_sdp) : std::string{});
                        },
                        [self](const char*) {
                            std::function<void(libwebrtc::RTCPeerConnectionState)> callback;
                            { std::lock_guard guard(self->mutex_); callback = self->callbacks_.peer_state; }
                            if (callback) callback(libwebrtc::RTCPeerConnectionStateFailed);
                        });
                },
                [self](const char*) {
                    std::function<void(libwebrtc::RTCPeerConnectionState)> callback;
                    { std::lock_guard guard(self->mutex_); callback = self->callbacks_.peer_state; }
                    if (callback) callback(libwebrtc::RTCPeerConnectionStateFailed);
                });
        },
        [self](const char*) {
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

void WebRtcPeerManager::publish(const CpuFrame& frame) {
    std::lock_guard guard(mutex_);
    if (closed_ || !source_) return;
    statistics_.recordCaptured();
    const auto start = std::chrono::steady_clock::now();
    source_->publish(frame);
    const auto elapsed = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - start).count();
    const double scale = std::min(1.0, std::min(1280.0 / frame.width, 720.0 / frame.height));
    const auto width = std::max(2u, (static_cast<std::uint32_t>(frame.width * scale) & ~1u));
    const auto height = std::max(2u, (static_cast<std::uint32_t>(frame.height * scale) & ~1u));
    statistics_.recordSubmitted(width, height, elapsed);
}

StreamStatistics::Snapshot WebRtcPeerManager::statistics() const noexcept {
    return statistics_.snapshot();
}

void WebRtcPeerManager::close() noexcept {
    libwebrtc::scoped_refptr<libwebrtc::RTCPeerConnection> peer;
    libwebrtc::scoped_refptr<libwebrtc::RTCPeerConnectionFactory> factory;
    {
        std::lock_guard guard(mutex_);
        if (!initialized_ || closed_) return;
        closed_ = true;
        pending_candidates_.clear();
        peer = peer_;
        factory = factory_;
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
