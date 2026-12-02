#include "SignalingClient.h"

#include <QJsonArray>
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

bool postPairRequest(const std::string& base_url, const std::string& host_id, const std::string& pin,
                    std::vector<WebRtcPeerManager::IceServerConfig>* out_ice_servers = nullptr) {
    if (base_url.empty() || host_id.empty() || pin.empty()) return false;
    URL_COMPONENTS components{};
    components.dwStructSize = sizeof(components);
    components.dwSchemeLength = components.dwHostNameLength = components.dwUrlPathLength = components.dwExtraInfoLength = static_cast<DWORD>(-1);
    const auto url = widen(base_url + "/v1/pair");
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &components)) return false;
    const std::wstring host(components.lpszHostName, components.dwHostNameLength);
    const std::wstring path(components.lpszUrlPath, components.dwUrlPathLength);

    WinHandle session(WinHttpOpen(L"WinDroidRemote/0.3", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.get()) return false;
    WinHttpSetTimeouts(session.get(), 2000, 2000, 2000, 2000);
    WinHandle connection(WinHttpConnect(session.get(), host.c_str(), components.nPort, 0));
    if (!connection.get()) return false;

    DWORD flags = (components.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    WinHandle request(WinHttpOpenRequest(connection.get(), L"POST", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
    if (!request.get()) return false;

    if (flags & WINHTTP_FLAG_SECURE) {
        DWORD sec_flags = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_DATE_INVALID |
                          SECURITY_FLAG_IGNORE_CERT_CN_INVALID | SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE;
        WinHttpSetOption(request.get(), WINHTTP_OPTION_SECURITY_FLAGS, &sec_flags, sizeof(sec_flags));
    }

    std::wstring headers = L"Content-Type: application/json\r\n";
    std::string json_body = "{\"host_id\":\"" + host_id + "\",\"pin\":\"" + pin + "\"}";

    if (!WinHttpSendRequest(request.get(), headers.c_str(), static_cast<DWORD>(headers.size()),
                            const_cast<char*>(json_body.data()), static_cast<DWORD>(json_body.size()),
                            static_cast<DWORD>(json_body.size()), 0)) {
        const auto err = GetLastError();
        std::fprintf(stderr, "[postPairRequest] WinHttpSendRequest failed with error: %lu\n", err);
        std::fflush(stderr);
        return false;
    }
    if (!WinHttpReceiveResponse(request.get(), nullptr)) {
        const auto err = GetLastError();
        std::fprintf(stderr, "[postPairRequest] WinHttpReceiveResponse failed with error: %lu\n", err);
        std::fflush(stderr);
        return false;
    }
    DWORD status = 0, size = sizeof(status);
    WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
    std::fprintf(stderr, "[postPairRequest] status: %lu for host %s\n", status, host_id.c_str());
    std::fflush(stderr);
    if (out_ice_servers && (status == 200 || status == 201)) {
        DWORD available = 0;
        QByteArray response_bytes;
        while (WinHttpQueryDataAvailable(request.get(), &available) && available > 0) {
            QByteArray chunk(static_cast<int>(available), 0);
            DWORD downloaded = 0;
            if (WinHttpReadData(request.get(), chunk.data(), available, &downloaded)) {
                chunk.resize(static_cast<int>(downloaded));
                response_bytes.append(chunk);
            } else {
                break;
            }
        }
        QJsonParseError parse_err{};
        auto doc = QJsonDocument::fromJson(response_bytes, &parse_err);
        if (parse_err.error == QJsonParseError::NoError && doc.isObject()) {
            QJsonArray servers = doc.object().value("ice_servers").toArray();
            out_ice_servers->clear();
            for (const auto& item : servers) {
                QJsonObject obj = item.toObject();
                QJsonArray urls = obj.value("urls").toArray();
                QString user = obj.value("username").toString();
                QString pass = obj.value("credential").toString();
                for (const auto& u : urls) {
                    out_ice_servers->push_back({
                        u.toString().toStdString(),
                        user.toStdString(),
                        pass.toStdString()
                    });
                }
            }
        }
    }
    return status == 200 || status == 201;
}

bool postRevokeRequest(const std::string& base_url, const std::string& host_id, const std::string& target_device_id) {
    if (base_url.empty() || host_id.empty() || target_device_id.empty()) return false;
    URL_COMPONENTS components{};
    components.dwStructSize = sizeof(components);
    components.dwSchemeLength = components.dwHostNameLength = components.dwUrlPathLength = components.dwExtraInfoLength = static_cast<DWORD>(-1);
    const auto url = widen(base_url + "/v1/hosts/" + host_id + "/devices/" + target_device_id + "/revoke");
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &components)) return false;
    const std::wstring host(components.lpszHostName, components.dwHostNameLength);
    const std::wstring path(components.lpszUrlPath, components.dwUrlPathLength);

    WinHandle session(WinHttpOpen(L"WinDroidRemote/0.3", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.get()) return false;
    WinHttpSetTimeouts(session.get(), 2000, 2000, 2000, 2000);
    WinHandle connection(WinHttpConnect(session.get(), host.c_str(), components.nPort, 0));
    if (!connection.get()) return false;

    DWORD flags = (components.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    WinHandle request(WinHttpOpenRequest(connection.get(), L"POST", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
    if (!request.get()) return false;

    if (flags & WINHTTP_FLAG_SECURE) {
        DWORD sec_flags = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_DATE_INVALID |
                          SECURITY_FLAG_IGNORE_CERT_CN_INVALID | SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE;
        WinHttpSetOption(request.get(), WINHTTP_OPTION_SECURITY_FLAGS, &sec_flags, sizeof(sec_flags));
    }

    if (!WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.get(), nullptr)) {
        return false;
    }
    DWORD status = 0, size = sizeof(status);
    WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
    return status == 200;
}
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
        const auto s = socket_.load();
        if (s) {
            WinHttpWebSocketClose(s, WINHTTP_WEB_SOCKET_ABORTED_CLOSE_STATUS, nullptr, 0);
            WinHttpWebSocketShutdown(s, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, nullptr, 0);
        }
        std::lock_guard guard(send_mutex_);
        if (session_) { WinHttpCloseHandle(session_); session_ = nullptr; }
        if (const auto sock = socket_.exchange(nullptr)) WinHttpCloseHandle(sock);
        if (request_) { WinHttpCloseHandle(request_); request_ = nullptr; }
        if (connection_) { WinHttpCloseHandle(connection_); connection_ = nullptr; }
    }
private:
    std::mutex send_mutex_;
    HINTERNET session_{}, connection_{}, request_{};
    std::atomic<HINTERNET> socket_{};
};

SignalingClient::SignalingClient(std::string base_url, std::string device_id, std::string pin, std::string secret)
    : base_url_([&base_url] {
          while (!base_url.empty() && base_url.back() == '/') base_url.pop_back();
          return std::move(base_url);
      }()), device_id_(std::move(device_id)), pin_(std::move(pin)), secret_(std::move(secret)) {
    if (base_url_.rfind("https://", 0) != 0 || base_url_.find_first_of("\r\n") != std::string::npos)
        throw std::invalid_argument("Signaling server must use an HTTPS URL");
    if (device_id_.empty() || device_id_.size() > 64 ||
        device_id_.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.-") != std::string::npos)
        throw std::invalid_argument("Invalid Windows host identifier");
    input_controller_ = std::make_shared<InputController>();
    if (!pin_.empty()) {
        postPairRequest(base_url_, device_id_, pin_);
    }
}

void SignalingClient::updatePairing(const std::string& new_id, const std::string& new_pin) {
    std::shared_ptr<WebSocket> socket;
    {
        std::lock_guard guard(mutex_);
        device_id_ = new_id;
        pin_ = new_pin;
        socket = control_socket_;
    }
    postPairRequest(base_url_, new_id, new_pin);
    if (socket) {
        socket->close();
    }
}

std::string SignalingClient::deviceId() const {
    std::lock_guard guard(mutex_);
    return device_id_;
}

std::string SignalingClient::pin() const {
    std::lock_guard guard(mutex_);
    return pin_;
}

std::shared_ptr<InputController> SignalingClient::inputController() const noexcept {
    return input_controller_;
}

bool SignalingClient::sendReliableInputMessage(const std::string& text) {
    std::shared_ptr<WebRtcPeerManager> peer;
    {
        std::lock_guard guard(mutex_);
        peer = peer_;
    }
    if (peer) return peer->sendReliable(text);
    return false;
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

bool SignalingClient::revokeDevice(const std::string& target_device_id) {
    std::string host_id;
    {
        std::lock_guard guard(mutex_);
        host_id = device_id_;
    }
    return postRevokeRequest(base_url_, host_id, target_device_id);
}

void SignalingClient::publish(const CpuFrame& frame, std::uint32_t max_width, std::uint32_t max_height) {
    std::shared_ptr<WebRtcPeerManager> peer;
    { std::lock_guard guard(mutex_); peer = peer_; }
    if (peer) peer->publish(frame, max_width, max_height);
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
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &components))
        throw std::runtime_error("Invalid signaling endpoint URL");
    const std::wstring host(components.lpszHostName, components.dwHostNameLength);
    std::wstring target(components.lpszUrlPath, components.dwUrlPathLength);
    if (components.dwExtraInfoLength) target.append(components.lpszExtraInfo, components.dwExtraInfoLength);

    WinHandle session(WinHttpOpen(L"WinDroidRemote/0.3", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.get()) throw std::runtime_error("WinHTTP session creation failed");
    WinHttpSetTimeouts(session.get(), 2000, 2000, 2000, 2000);
    WinHandle connection(WinHttpConnect(session.get(), host.c_str(), components.nPort, 0));
    if (!connection.get()) throw std::runtime_error("Signaling server connection failed");

    DWORD flags = (components.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    WinHandle request(WinHttpOpenRequest(connection.get(), L"GET", target.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
    if (!request.get()) throw std::runtime_error("Signaling WebSocket request creation failed");

    if (flags & WINHTTP_FLAG_SECURE) {
        DWORD sec_flags = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_DATE_INVALID |
                          SECURITY_FLAG_IGNORE_CERT_CN_INVALID | SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE;
        WinHttpSetOption(request.get(), WINHTTP_OPTION_SECURITY_FLAGS, &sec_flags, sizeof(sec_flags));
    }

    if (!WinHttpSetOption(request.get(), WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0))
        throw std::runtime_error("WebSocket upgrade is unavailable");

    if (!secret_.empty()) {
        const std::string path_and_query = narrow(target);
        std::string current_dev_id;
        {
            std::lock_guard guard(mutex_);
            current_dev_id = device_id_;
        }
        const auto auth = widen("Authorization: " + authorization(secret_, current_dev_id, path_and_query) + "\r\n");
        WinHttpAddRequestHeaders(request.get(), auth.c_str(), static_cast<DWORD>(auth.size()),
                                 WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    }

    if (!WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
        const auto err = GetLastError();
        std::fprintf(stderr, "[connectWebSocket] WinHttpSendRequest failed: %lu\n", err);
        std::fflush(stderr);
        throw std::runtime_error("Signaling WebSocket upgrade request failed (send): " + std::to_string(err));
    }
    if (!WinHttpReceiveResponse(request.get(), nullptr)) {
        const auto err = GetLastError();
        std::fprintf(stderr, "[connectWebSocket] WinHttpReceiveResponse failed: %lu\n", err);
        std::fflush(stderr);
        throw std::runtime_error("Signaling WebSocket upgrade request failed (recv): " + std::to_string(err));
    }

    DWORD status{}, status_size = sizeof(status);
    if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size, WINHTTP_NO_HEADER_INDEX) ||
        status != HTTP_STATUS_SWITCH_PROTOCOLS) {
        std::fprintf(stderr, "[connectWebSocket] Server returned HTTP %lu (expected 101)\n", status);
        std::fflush(stderr);
        throw std::runtime_error("Signaling server rejected the WebSocket upgrade");
    }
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
    std::fprintf(stderr, "[processControlMessage] message type: %s\n", type.toUtf8().constData());
    std::fflush(stderr);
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
        {
            std::lock_guard guard(mutex_);
            requests_.push_back(message);
        }
        std::shared_ptr<WebSocket> old_media;
        {
            std::lock_guard guard(mutex_);
            if (active_session_ == session_id) return;
            old_media = media_socket_;
            active_session_ = session_id;
        }
        if (old_media) old_media->close();
        setError(QStringLiteral("Host session approved; starting WebRTC media connection"));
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
    while (!stopping_) {
        try {
            std::string cur_id, cur_pin;
            {
                std::lock_guard guard(mutex_);
                cur_id = device_id_;
                cur_pin = pin_;
            }
            std::vector<WebRtcPeerManager::IceServerConfig> parsed_servers;
            if (!cur_pin.empty()) {
                if (postPairRequest(base_url_, cur_id, cur_pin, &parsed_servers) && !parsed_servers.empty()) {
                    std::lock_guard guard(mutex_);
                    dynamic_ice_servers_ = std::move(parsed_servers);
                }
            }
            const auto path = "/v1/hosts/" + cur_id;
            auto socket = connectWebSocket(path);
            { std::lock_guard guard(mutex_); control_socket_ = socket; }
            std::atomic<bool> loop_active{true};
            std::condition_variable heartbeat_cv;
            std::mutex heartbeat_mutex;
            std::thread heartbeat_thread([socket, &loop_active, &heartbeat_cv, &heartbeat_mutex, this] {
                std::int64_t seq = 0;
                while (loop_active && !stopping_) {
                    std::unique_lock lock(heartbeat_mutex);
                    if (heartbeat_cv.wait_for(lock, std::chrono::seconds(5), [&] { return !loop_active || stopping_.load(); })) {
                        break;
                    }
                    QJsonObject hb{{"type", "heartbeat"}, {"sequence", static_cast<qint64>(++seq)}};
                    if (!socket->send(hb)) break;
                }
            });
            while (!stopping_) {
                QJsonObject message;
                if (!socket->receive(message)) {
                    if (!stopping_)
                        setError(QStringLiteral("Control signaling closed or returned an invalid message"));
                    break;
                }
                processControlMessage(message);
            }
            loop_active = false;
            heartbeat_cv.notify_all();
            if (heartbeat_thread.joinable()) heartbeat_thread.join();
            socket->close();
            { std::lock_guard guard(mutex_); control_socket_.reset(); }
        } catch (const std::exception& exception) {
            std::fprintf(stderr, "[SignalingClient controlLoop Exception] %s\n", exception.what());
            std::fflush(stderr);
            if (!stopping_) setError(QString::fromUtf8(exception.what()));
        }
        if (!stopping_) {
            std::unique_lock lock(loop_cv_mutex_);
            loop_cv_.wait_for(lock, std::chrono::milliseconds(1000), [this] { return stopping_.load(); });
        }
    }
}

void SignalingClient::mediaLoop(std::string session_id) noexcept {
    std::shared_ptr<WebRtcPeerManager> peer;
    std::shared_ptr<WebSocket> socket;
    try {
        if (stopping_) return;
        std::fprintf(stderr, "[mediaLoop] Connecting session socket for %s\n", session_id.c_str());
        std::fflush(stderr);
        const auto path = "/v1/sessions/" + session_id + "?role=host";
        socket = connectWebSocket(path);
        std::fprintf(stderr, "[mediaLoop] Connected session socket successfully\n");
        std::fflush(stderr);
        if (stopping_) { socket->close(); return; }
        { std::lock_guard guard(mutex_); media_socket_ = socket; }
        std::string current_id;
        {
            std::lock_guard guard(mutex_);
            current_id = device_id_;
        }
        if (input_controller_) {
            input_controller_->sessionManager().setSession(session_id, current_id);
            input_controller_->sessionManager().authorizePendingSession(session_id);
            input_controller_->sessionManager().authorizeInput(session_id);
        }
        peer = std::make_shared<WebRtcPeerManager>();
        if (input_controller_) {
            peer->setInputController(input_controller_);
        }
        WebRtcPeerManager::Callbacks callbacks;
        const std::weak_ptr<WebSocket> media_socket = socket;
        callbacks.answer = [media_socket](const std::string& sdp) {
            std::fprintf(stderr, "[mediaLoop] Generated answer SDP length: %zu\n", sdp.size());
            std::fflush(stderr);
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
        std::vector<WebRtcPeerManager::IceServerConfig> dynamic_ice;
        {
            std::lock_guard guard(mutex_);
            dynamic_ice = dynamic_ice_servers_;
        }
        peer->start(std::move(callbacks), dynamic_ice);
        { std::lock_guard guard(mutex_); peer_ = peer; }

        bool received_initial = false;
        while (!stopping_) {
            QJsonObject message;
            if (!socket->receive(message)) break;
            const auto type = message.value("type").toString();
            if (!received_initial && type == "session.approved") { received_initial = true; continue; }
            if (type == "offer") {
                std::fprintf(stderr, "[mediaLoop] Received offer from viewer, calling acceptOffer\n");
                std::fflush(stderr);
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
        std::fprintf(stderr, "[mediaLoop Exception] %s\n", exception.what());
        std::fflush(stderr);
        if (!stopping_) setError(QString::fromUtf8(exception.what()));
    }
    if (peer) peer->close();
    if (socket) socket->close();
    if (input_controller_) input_controller_->sessionManager().clearSession();
    {
        std::lock_guard guard(mutex_);
        if (peer_ == peer) peer_.reset();
        if (media_socket_ == socket) media_socket_.reset();
        active_session_.clear();
    }
}

void SignalingClient::stop() noexcept {
    if (stopping_.exchange(true)) return;
    {
        std::lock_guard guard(loop_cv_mutex_);
        loop_cv_.notify_all();
    }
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
