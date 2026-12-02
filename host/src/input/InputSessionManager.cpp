#include "InputSessionManager.h"

namespace windroid {

void InputSessionManager::setRevocationCallback(RevocationCallback cb) {
    std::lock_guard lock(mutex_);
    on_revocation_ = std::move(cb);
}

void InputSessionManager::setSession(const std::string& session_id, const std::string& device_id) {
    RevocationCallback cb;
    {
        std::lock_guard lock(mutex_);
        if (input_authorized_ && active_session_id_ != session_id) {
            cb = on_revocation_;
        }
        active_session_id_ = session_id;
        device_id_ = device_id;
        if (!pending_session_id_.empty() && pending_session_id_ == session_id) {
            input_authorized_ = true;
            pending_session_id_.clear();
        } else {
            input_authorized_ = false;
        }
    }
    if (cb) cb();
}

void InputSessionManager::authorizePendingSession(const std::string& session_id) {
    std::lock_guard lock(mutex_);
    if (!active_session_id_.empty() && active_session_id_ == session_id) {
        input_authorized_ = true;
        pending_session_id_.clear();
    } else {
        pending_session_id_ = session_id;
    }
}

void InputSessionManager::authorizeInput(const std::string& session_id) {
    std::lock_guard lock(mutex_);
    if (!active_session_id_.empty() && active_session_id_ == session_id) {
        input_authorized_ = true;
        pending_session_id_.clear();
    }
}

void InputSessionManager::revokeInput() {
    RevocationCallback cb;
    {
        std::lock_guard lock(mutex_);
        pending_session_id_.clear();
        if (input_authorized_) {
            input_authorized_ = false;
            cb = on_revocation_;
        }
    }
    if (cb) cb();
}

void InputSessionManager::clearSession() {
    RevocationCallback cb;
    {
        std::lock_guard lock(mutex_);
        pending_session_id_.clear();
        if (input_authorized_) {
            cb = on_revocation_;
        }
        active_session_id_.clear();
        device_id_.clear();
        input_authorized_ = false;
    }
    if (cb) cb();
}

bool InputSessionManager::isInputAuthorized(const std::string& session_id) const {
    std::lock_guard lock(mutex_);
    return input_authorized_ && !active_session_id_.empty() && active_session_id_ == session_id;
}

std::string InputSessionManager::activeSessionId() const {
    std::lock_guard lock(mutex_);
    return active_session_id_;
}

std::string InputSessionManager::deviceId() const {
    std::lock_guard lock(mutex_);
    return device_id_;
}

bool InputSessionManager::isAuthorized() const {
    std::lock_guard lock(mutex_);
    return input_authorized_;
}

} // namespace windroid
