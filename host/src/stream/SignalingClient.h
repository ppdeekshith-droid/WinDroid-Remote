#pragma once

#include "WebRtcPeerManager.h"
#include "input/InputController.h"

#include <QJsonObject>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace windroid {
class SignalingClient final {
public:
    SignalingClient(std::string https_base_url, std::string device_id, std::string pin = "", std::string shared_secret = "");
    ~SignalingClient();
    SignalingClient(const SignalingClient&) = delete;
    SignalingClient& operator=(const SignalingClient&) = delete;

    void start();
    void updatePairing(const std::string& new_id, const std::string& new_pin);
    std::string deviceId() const;
    std::string pin() const;
    std::deque<QJsonObject> takeRequests();
    bool approveSession(const QString& session_id, bool approved);
    bool revokeDevice(const std::string& target_device_id);
    void publish(const CpuFrame& frame, std::uint32_t max_width = 1280, std::uint32_t max_height = 720);
    bool streaming() const;
    bool sessionActive() const;
    StreamStatistics::Snapshot statistics() const noexcept;
    std::shared_ptr<InputController> inputController() const noexcept;
    bool sendReliableInputMessage(const std::string& text);
    QString error() const;
    void stop() noexcept;

private:
    class WebSocket;
    void controlLoop() noexcept;
    void mediaLoop(std::string session_id) noexcept;
    std::shared_ptr<WebSocket> connectWebSocket(const std::string& path);
    void processControlMessage(const QJsonObject& message);
    void setError(QString error);

    const std::string base_url_;
    std::string device_id_;
    std::string pin_;
    const std::string secret_;
    std::atomic<bool> stopping_{};
    mutable std::mutex mutex_;
    std::mutex thread_mutex_;
    std::deque<QJsonObject> requests_;
    QString error_;
    std::string active_session_;
    std::shared_ptr<WebSocket> control_socket_;
    std::shared_ptr<WebSocket> media_socket_;
    std::shared_ptr<WebRtcPeerManager> peer_;
    std::vector<WebRtcPeerManager::IceServerConfig> dynamic_ice_servers_;
    std::shared_ptr<InputController> input_controller_;
    std::mutex loop_cv_mutex_;
    std::condition_variable loop_cv_;
    std::thread control_thread_;
    std::thread media_thread_;
};
} // namespace windroid
