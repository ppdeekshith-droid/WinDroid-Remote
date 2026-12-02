#pragma once

#include <functional>
#include <mutex>
#include <string>

namespace windroid {

class InputSessionManager {
public:
    using RevocationCallback = std::function<void()>;

    InputSessionManager() = default;

    void setRevocationCallback(RevocationCallback cb);

    void setSession(const std::string& session_id, const std::string& device_id);
    void authorizePendingSession(const std::string& session_id);
    void authorizeInput(const std::string& session_id);
    void revokeInput();
    void clearSession();

    bool isInputAuthorized(const std::string& session_id) const;
    std::string activeSessionId() const;
    std::string deviceId() const;
    bool isAuthorized() const;

private:
    mutable std::mutex mutex_;
    std::string active_session_id_;
    std::string pending_session_id_;
    std::string device_id_;
    bool input_authorized_{false};
    RevocationCallback on_revocation_;
};

} // namespace windroid
