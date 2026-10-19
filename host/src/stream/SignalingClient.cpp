#include "SignalingClient.h"

#include <QJsonDocument>
#include <QJsonParseError>
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <stdexcept>
#include <utility>
#include <vector>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "bcrypt.lib")

namespace windroid {
namespace {
std::wstring widen(const std::string& value) {
    if (value.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
        static_cast<int>(value.size()), nullptr, 0);
    if (!size) throw std::runtime_error("Invalid UTF-8 in signaling configuration");
    std::wstring result(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
        static_cast<int>(value.size()), result.data(), size);
    return result;
}

std::string narrow(const std::wstring& value) {
    if (value.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
        static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (!size) throw std::runtime_error("Invalid signaling URL encoding");
    std::string result(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
        static_cast<int>(value.size()), result.data(), size, nullptr, nullptr);
    return result;
}

std::vector<std::uint8_t> hash(const std::uint8_t* data, std::size_t length, const std::wstring& algorithm) {
    BCRYPT_ALG_HANDLE provider{};
    BCRYPT_HASH_HANDLE handle{};
    DWORD object_size{}, digest_size{}, written{};
    if (BCryptOpenAlgorithmProvider(&provider, algorithm.c_str(), nullptr, 0) < 0)
        throw std::runtime_error("Windows cryptographic provider could not be opened");
    std::vector<std::uint8_t> object, digest;
    try {
        if (BCryptGetProperty(provider, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&object_size),
                sizeof(object_size), &written, 0) < 0 ||
            BCryptGetProperty(provider, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&digest_size),
                sizeof(digest_size), &written, 0) < 0)
            throw std::runtime_error("Windows HMAC configuration failed");
        object.resize(object_size); digest.resize(digest_size);
        if (BCryptCreateHash(provider, &handle, object.data(), object_size, nullptr, 0, 0) < 0 ||
            BCryptHashData(handle, const_cast<PUCHAR>(data), static_cast<ULONG>(length), 0) < 0 ||
            BCryptFinishHash(handle, digest.data(), digest_size, 0) < 0)
            throw std::runtime_error("Windows cryptographic digest operation failed");
        BCryptDestroyHash(handle); handle = nullptr;
        BCryptCloseAlgorithmProvider(provider, 0); provider = nullptr;
    } catch (...) {
        if (handle) BCryptDestroyHash(handle);
        if (provider) BCryptCloseAlgorithmProvider(provider, 0);
        throw;
    }
    return digest;
}

std::vector<std::uint8_t> hmac(const std::string& secret, const std::string& message) {
    BCRYPT_ALG_HANDLE provider{};
    BCRYPT_HASH_HANDLE handle{};
    DWORD object_size{}, digest_size{}, written{};
    if (BCryptOpenAlgorithmProvider(&provider, BCRYPT_SHA256_ALGORITHM, nullptr,
                                    BCRYPT_ALG_HANDLE_HMAC_FLAG) < 0)
        throw std::runtime_error("Windows HMAC provider could not be opened");
    std::vector<std::uint8_t> object, digest;
    try {
        if (BCryptGetProperty(provider, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&object_size),
                sizeof(object_size), &written, 0) < 0 ||
            BCryptGetProperty(provider, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&digest_size),
                sizeof(digest_size), &written, 0) < 0)
            throw std::runtime_error("Windows cryptographic digest configuration failed");
        object.resize(object_size); digest.resize(digest_size);
        if (BCryptCreateHash(provider, &handle, object.data(), object_size,
                reinterpret_cast<PUCHAR>(const_cast<char*>(secret.data())),
                static_cast<ULONG>(secret.size()), 0) < 0 ||
            BCryptHashData(handle, reinterpret_cast<PUCHAR>(const_cast<char*>(message.data())),
                static_cast<ULONG>(message.size()), 0) < 0 ||
            BCryptFinishHash(handle, digest.data(), digest_size, 0) < 0)
            throw std::runtime_error("Windows HMAC operation failed");
        BCryptDestroyHash(handle); handle = nullptr;
        BCryptCloseAlgorithmProvider(provider, 0); provider = nullptr;
    } catch (...) {
        if (handle) BCryptDestroyHash(handle);
        if (provider) BCryptCloseAlgorithmProvider(provider, 0);
        throw;
    }
    return digest;
}

std::string hex(const std::vector<std::uint8_t>& data) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(data.size() * 2);
    for (const auto byte : data) { result.push_back(digits[byte >> 4]); result.push_back(digits[byte & 15]); }
    return result;
}

std::string base64Url(const std::uint8_t* bytes, std::size_t length) {
    static constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string result;
    for (std::size_t i = 0; i < length; i += 3) {
        const auto a = bytes[i];
        const auto b = i + 1 < length ? bytes[i + 1] : 0;
        const auto c = i + 2 < length ? bytes[i + 2] : 0;
        result.push_back(alphabet[a >> 2]);
        result.push_back(alphabet[((a & 3) << 4) | (b >> 4)]);
        if (i + 1 < length) result.push_back(alphabet[((b & 15) << 2) | (c >> 6)]);
        if (i + 2 < length) result.push_back(alphabet[c & 63]);
    }
    return result;
}

std::string authorization(const std::string& secret, const std::string& device_id,
                          const std::string& path_and_query) {
    std::array<std::uint8_t, 24> random{};
    if (BCryptGenRandom(nullptr, random.data(), static_cast<ULONG>(random.size()),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
        throw std::runtime_error("Windows secure random generator failed");
    const auto nonce = base64Url(random.data(), random.size());
    const auto timestamp = std::to_string(std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
    const auto empty_hash = hex(hash(reinterpret_cast<const std::uint8_t*>(""), 0, BCRYPT_SHA256_ALGORITHM));
    const std::string message = "GET\n" + path_and_query + "\n" + timestamp + "\n" + nonce + "\n" + empty_hash;
    return "WD-HMAC " + device_id + ":" + timestamp + ":" + nonce + ":" + hex(hmac(secret, message));
}

struct WinHandle {
    HINTERNET value{};
    WinHandle() = default;
    explicit WinHandle(HINTERNET handle) : value(handle) {}
    ~WinHandle() { if (value) WinHttpCloseHandle(value); }
    WinHandle(const WinHandle&) = delete;
    WinHandle& operator=(const WinHandle&) = delete;
    HINTERNET get() const { return value; }
};
}

class SignalingClient::WebSocket final {
public:
    WebSocket(HINTERNET session, HINTERNET connection, HINTERNET request, HINTERNET socket)
        : session_(session), connection_(connection), request_(request), socket_(socket) {}
    ~WebSocket() { close(); }

    bool send(const QJsonObject& object) {
        const auto bytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
        std::lock_guard guard(send_mutex_);
        const auto socket = socket_.load();
        if (!socket) return false;
        const auto status = WinHttpWebSocketSend(socket, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE,
            const_cast<char*>(bytes.constData()), static_cast<DWORD>(bytes.size()));
        return status == NO_ERROR;
    }

    bool receive(QJsonObject& result) {
        const auto socket = socket_.load();
        if (!socket) return false;
        QByteArray bytes;
        std::array<char, 8192> buffer{};
        for (;;) {
            DWORD read{};
            WINHTTP_WEB_SOCKET_BUFFER_TYPE type{};
            const auto status = WinHttpWebSocketReceive(socket, buffer.data(),
                static_cast<DWORD>(buffer.size()), &read, &type);
            if (status != NO_ERROR || type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) return false;
            if (type != WINHTTP_WEB_SOCKET_UTF8_FRAGMENT_BUFFER_TYPE &&
                type != WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE) return false;
            if (bytes.size() + static_cast<qsizetype>(read) > 2 * 1024 * 1024) return false;
            bytes.append(buffer.data(), static_cast<qsizetype>(read));
            if (type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE) break;
        }
        QJsonParseError parse_error{};
        const auto document = QJsonDocument::fromJson(bytes, &parse_error);
        if (parse_error.error != QJsonParseError::NoError || !document.isObject()) return false;
        result = document.object();
        return true;
    }

    void close() noexcept {
        std::lock_guard guard(send_mutex_);
        if (const auto socket = socket_.exchange(nullptr)) WinHttpCloseHandle(socket);
        if (request_) { WinHttpCloseHandle(request_); request_ = nullptr; }
        if (connection_) { WinHttpCloseHandle(connection_); connection_ = nullptr; }
        if (session_) { WinHttpCloseHandle(session_); session_ = nullptr; }
    }
private:
    std::mutex send_mutex_;
    HINTERNET session_{}, connection_{}, request_{};
    std::atomic<HINTERNET> socket_{};
};

SignalingClient::SignalingClient(std::string base_url, std::string device_id, std::string secret)
    : base_url_([&base_url] {
          while (!base_url.empty() && base_url.back() == '/') base_url.pop_back();
          return std::move(base_url);
      }()), device_id_(std::move(device_id)), secret_(std::move(secret)) {
    if (base_url_.rfind("https://", 0) != 0 || base_url_.find_first_of("\r\n") != std::string::npos)
        throw std::invalid_argument("Signaling server must use an HTTPS URL");
    if (device_id_.empty() || device_id_.size() > 64 ||
        device_id_.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.-") != std::string::npos)
        throw std::invalid_argument("Invalid Windows host identifier");
    if (secret_.size() < 32) throw std::invalid_argument("WD_SIGNALING_SECRET must contain at least 32 bytes");
}

SignalingClient::~SignalingClient() { stop(); }

void SignalingClient::start() {
    if (control_thread_.joinable()) return;
    stopping_ = false;
    control_thread_ = std::thread([this] { controlLoop(); });
}

std::deque<QJsonObject> SignalingClient::takeRequests() {
    std::lock_guard guard(mutex_);
    std::deque<QJsonObject> result;
    result.swap(requests_);
    return result;
}

bool SignalingClient::approveSession(const QString& session_id, bool approved) {
    std::shared_ptr<WebSocket> socket;
    {
        std::lock_guard guard(mutex_);
        socket = control_socket_;
    }
    if (!socket) {
        setError(QStringLiteral("Host approval failed: control signaling is disconnected"));
        return false;
    }
    QJsonObject message{{"type", approved ? "session.approve" : "session.reject"},
                        {"session_id", session_id}};
    if (!approved) message.insert("reason", "host_denied");
    if (!socket->send(message)) {
        setError(QStringLiteral("Host approval decision could not be sent"));
        return false;
    }
    setError(QStringLiteral("Host approval decision sent; waiting for server confirmation"));
    return true;
}

void SignalingClient::publish(const CpuFrame& frame) {
    std::shared_ptr<WebRtcPeerManager> peer;
    { std::lock_guard guard(mutex_); peer = peer_; }
    if (peer) peer->publish(frame);
}

bool SignalingClient::streaming() const {
    std::lock_guard guard(mutex_);
    return peer_ != nullptr;
}

bool SignalingClient::sessionActive() const {
    std::lock_guard guard(mutex_);
    return !active_session_.empty();
}

StreamStatistics::Snapshot SignalingClient::statistics() const noexcept {
    std::shared_ptr<WebRtcPeerManager> peer;
    { std::lock_guard guard(mutex_); peer = peer_; }
    return peer ? peer->statistics() : StreamStatistics::Snapshot{};
}

QString SignalingClient::error() const {
    std::lock_guard guard(mutex_);
    return error_;
}

void SignalingClient::setError(QString error) {
    std::lock_guard guard(mutex_);
    error_ = std::move(error);
}

std::shared_ptr<SignalingClient::WebSocket> SignalingClient::connectWebSocket(const std::string& path) {
    URL_COMPONENTS components{};
    components.dwStructSize = sizeof(components);
    components.dwSchemeLength = components.dwHostNameLength = components.dwUrlPathLength =
        components.dwExtraInfoLength = static_cast<DWORD>(-1);
    const auto url = widen(base_url_ + path);
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &components) ||
        components.nScheme != INTERNET_SCHEME_HTTPS)
        throw std::runtime_error("Invalid HTTPS signaling endpoint");
    const std::wstring host(components.lpszHostName, components.dwHostNameLength);
    std::wstring target(components.lpszUrlPath, components.dwUrlPathLength);
    if (components.dwExtraInfoLength) target.append(components.lpszExtraInfo, components.dwExtraInfoLength);

    WinHandle session(WinHttpOpen(L"WinDroidRemote/0.3", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.get()) throw std::runtime_error("WinHTTP session creation failed");
    WinHttpSetTimeouts(session.get(), 10000, 10000, 10000, 10000);
    WinHandle connection(WinHttpConnect(session.get(), host.c_str(), components.nPort, 0));
    if (!connection.get()) throw std::runtime_error("Signaling server connection failed");
    WinHandle request(WinHttpOpenRequest(connection.get(), L"GET", target.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!request.get()) throw std::runtime_error("Signaling WebSocket request creation failed");
    if (!WinHttpSetOption(request.get(), WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0))
        throw std::runtime_error("WebSocket upgrade is unavailable");
    const std::string path_and_query = narrow(target);
    const auto auth = widen("Authorization: " + authorization(secret_, device_id_, path_and_query) + "\r\n");
    if (!WinHttpAddRequestHeaders(request.get(), auth.c_str(), static_cast<DWORD>(auth.size()),
                                  WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE) ||
        !WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.get(), nullptr))
        throw std::runtime_error("Signaling WebSocket authentication failed");
    DWORD status{}, status_size = sizeof(status);
    if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size, WINHTTP_NO_HEADER_INDEX) ||
        status != HTTP_STATUS_SWITCH_PROTOCOLS)
        throw std::runtime_error("Signaling server rejected the authenticated WebSocket upgrade");
    HINTERNET raw_socket = WinHttpWebSocketCompleteUpgrade(request.get(), 0);
    if (!raw_socket) throw std::runtime_error("Signaling WebSocket upgrade failed");
    auto result = std::make_shared<WebSocket>(session.get(), connection.get(), request.get(), raw_socket);
    session.value = nullptr;
    connection.value = nullptr;
    request.value = nullptr;
    return result;
}

void SignalingClient::processControlMessage(const QJsonObject& message) {
    const auto type = message.value("type").toString();
    if (type == "session.requested") {
        std::lock_guard guard(mutex_);
        if (requests_.size() < 32) {
            requests_.push_back(message);
            error_ = QStringLiteral("Session request received from %1")
                .arg(message.value("device_id").toString());
        } else {
            error_ = QStringLiteral("Windows approval queue is full; a session request was rejected");
        }
    } else if (type == "session.approved") {
        const auto session_id = message.value("session_id").toString().toStdString();
        if (session_id.empty()) return;
        if (stopping_) return;
        std::shared_ptr<WebSocket> old_media;
        {
            std::lock_guard guard(mutex_);
            if (active_session_ == session_id) return;
            old_media = media_socket_;
            active_session_ = session_id;
        }
        if (old_media) old_media->close();
        setError(QStringLiteral("Host approval accepted; starting WebRTC media connection"));
        std::lock_guard thread_guard(thread_mutex_);
        if (media_thread_.joinable()) media_thread_.join();
        media_thread_ = std::thread([this, session_id] { mediaLoop(session_id); });
    } else if (type == "disconnected" || type == "session.rejected") {
        setError(QString::fromStdString(message.value("reason").toString().toStdString()));
    } else if (!type.isEmpty()) {
        setError(QStringLiteral("Unrecognized control signaling message: %1").arg(type));
    }
}

void SignalingClient::controlLoop() noexcept {
    try {
        const auto path = "/v1/hosts/" + device_id_;
        auto socket = connectWebSocket(path);
        { std::lock_guard guard(mutex_); control_socket_ = socket; }
        while (!stopping_) {
            QJsonObject message;
            if (!socket->receive(message)) {
                if (!stopping_)
                    setError(QStringLiteral("Control signaling closed or returned an invalid message"));
                break;
            }
            processControlMessage(message);
        }
        socket->close();
    } catch (const std::exception& exception) {
        if (!stopping_) setError(QString::fromUtf8(exception.what()));
    }
}

void SignalingClient::mediaLoop(std::string session_id) noexcept {
    std::shared_ptr<WebRtcPeerManager> peer;
    std::shared_ptr<WebSocket> socket;
    try {
        if (stopping_) return;
        const auto path = "/v1/sessions/" + session_id + "?role=host";
        socket = connectWebSocket(path);
        if (stopping_) { socket->close(); return; }
        { std::lock_guard guard(mutex_); media_socket_ = socket; }
        peer = std::make_shared<WebRtcPeerManager>();
        WebRtcPeerManager::Callbacks callbacks;
        const std::weak_ptr<WebSocket> media_socket = socket;
        callbacks.answer = [media_socket](const std::string& sdp) {
            const auto current = media_socket.lock();
            if (current) current->send(QJsonObject{{"type", "answer"}, {"sdp", QString::fromStdString(sdp)}});
        };
        callbacks.ice_candidate = [media_socket](const std::string& candidate, const std::string& mid, int mline) {
            const auto current = media_socket.lock();
            if (current) current->send(QJsonObject{{"type", "ice_candidate"},
                {"candidate", QString::fromStdString(candidate)}, {"sdp_mid", QString::fromStdString(mid)},
                {"sdp_mline_index", mline}});
        };
        callbacks.peer_state = [media_socket](libwebrtc::RTCPeerConnectionState state) {
            if (state == libwebrtc::RTCPeerConnectionStateFailed) {
                if (const auto current = media_socket.lock())
                    current->send(QJsonObject{{"type", "disconnect"}, {"reason", "webrtc_failed"}});
            }
        };
        peer->start(std::move(callbacks));
        { std::lock_guard guard(mutex_); peer_ = peer; }

        bool received_initial = false;
        while (!stopping_) {
            QJsonObject message;
            if (!socket->receive(message)) break;
            const auto type = message.value("type").toString();
            if (!received_initial && type == "session.approved") { received_initial = true; continue; }
            if (type == "offer") {
                peer->acceptOffer(message.value("sdp").toString().toStdString());
            } else if (type == "ice_candidate") {
                peer->addIceCandidate(message.value("candidate").toString().toStdString(),
                    message.value("sdp_mid").toString().toStdString(),
                    message.value("sdp_mline_index").toInt());
            } else if (type == "disconnected") {
                break;
            } else if (type == "heartbeat") {
                continue;
            }
        }
    } catch (const std::exception& exception) {
        if (!stopping_) setError(QString::fromUtf8(exception.what()));
    }
    if (peer) peer->close();
    if (socket) socket->close();
    {
        std::lock_guard guard(mutex_);
        if (peer_ == peer) peer_.reset();
        if (media_socket_ == socket) media_socket_.reset();
        active_session_.clear();
    }
}

void SignalingClient::stop() noexcept {
    if (stopping_.exchange(true)) return;
    std::shared_ptr<WebSocket> control, media;
    std::shared_ptr<WebRtcPeerManager> peer;
    {
        std::lock_guard guard(mutex_);
        control = control_socket_; media = media_socket_; peer = peer_;
    }
    if (control) control->close();
    if (media) media->close();
    if (peer) peer->close();
    if (control_thread_.joinable()) control_thread_.join();
    std::lock_guard thread_guard(thread_mutex_);
    if (media_thread_.joinable()) media_thread_.join();
}
} // namespace windroid
