// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/signaling/signal_socket.h"

#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string_view>

#if SH_HAVE_DATACHANNEL
#include <rtc/rtc.hpp>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#endif
#endif

namespace sh::net {

#if SH_HAVE_DATACHANNEL

namespace {

constexpr std::size_t kMaxText = 128 * 1024;
constexpr std::size_t kMaxQueued = 512;

class RtcSocket final : public SignalSocket, public std::enable_shared_from_this<RtcSocket> {
public:
    explicit RtcSocket(std::shared_ptr<rtc::WebSocket> ws, bool open) : ws_(std::move(ws)) {
        state_ = open ? State::Open : State::Connecting;
    }

    void hook() {
        std::weak_ptr<RtcSocket> weak = shared_from_this();
        ws_->onOpen([weak] {
            if (auto self = weak.lock()) {
                std::lock_guard<std::mutex> lock(self->mutex_);
                self->state_ = State::Open;
            }
        });
        ws_->onClosed([weak] {
            if (auto self = weak.lock()) {
                std::lock_guard<std::mutex> lock(self->mutex_);
                self->state_ = State::Closed;
            }
        });
        ws_->onError([weak](std::string) {
            if (auto self = weak.lock()) {
                std::lock_guard<std::mutex> lock(self->mutex_);
                self->state_ = State::Closed;
            }
        });
        ws_->onMessage([](rtc::binary) {},
                       [weak](rtc::string text) {
                           auto self = weak.lock();
                           if (!self || text.size() > kMaxText) return;
                           std::lock_guard<std::mutex> lock(self->mutex_);
                           if (self->inbox_.size() < kMaxQueued) self->inbox_.push_back(std::move(text));
                       });
    }

    ~RtcSocket() override {
        ws_->resetCallbacks();
        try {
            ws_->close();
        } catch (const std::exception&) {
        }
    }

    bool send(const std::string& text) override {
        try {
            return ws_->isOpen() && ws_->send(text);
        } catch (const std::exception&) {
            return false;
        }
    }

    std::vector<std::string> take() override {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::string> out;
        out.swap(inbox_);
        return out;
    }

    State state() const override {
        std::lock_guard<std::mutex> lock(mutex_);
        return state_;
    }

    std::string remote_address() const override { return ws_->remoteAddress().value_or(""); }

    void close() override {
        try {
            ws_->close();
        } catch (const std::exception&) {
        }
    }

private:
    std::shared_ptr<rtc::WebSocket> ws_;
    mutable std::mutex mutex_;
    State state_ = State::Connecting;
    std::vector<std::string> inbox_;
};

class RtcServer final : public SignalServer {
public:
    explicit RtcServer(rtc::WebSocketServer::Configuration config)
        : server_(std::make_unique<rtc::WebSocketServer>(config)) {
        server_->onClient([this](std::shared_ptr<rtc::WebSocket> ws) {
            auto socket = std::make_shared<RtcSocket>(ws, false);
            socket->hook();
            std::lock_guard<std::mutex> lock(mutex_);
            if (pending_.size() < 16) pending_.push_back(std::move(socket));
        });
    }
    ~RtcServer() override { stop(); }

    std::uint16_t port() const override { return server_ ? server_->port() : 0; }

    std::vector<std::shared_ptr<SignalSocket>> take_clients() override {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::shared_ptr<SignalSocket>> out;
        out.swap(pending_);
        return out;
    }

    void stop() override {
        if (server_) {
            server_->stop();
            server_.reset();
        }
    }

private:
    std::unique_ptr<rtc::WebSocketServer> server_;
    std::mutex mutex_;
    std::vector<std::shared_ptr<SignalSocket>> pending_;
};

constexpr std::string_view kPemBegin = "-----BEGIN CERTIFICATE-----";
constexpr std::string_view kPemEnd = "-----END CERTIFICATE-----";

// The certificates of PEM `text` (a file of Android's store also holds a readable dump of its certificate).
void append_pem_blocks(std::string_view text, std::string& out) {
    std::size_t at = 0;
    while ((at = text.find(kPemBegin, at)) != std::string_view::npos) {
        const std::size_t end = text.find(kPemEnd, at);
        if (end == std::string_view::npos) break;
        out.append(text.substr(at, end + kPemEnd.size() - at));
        out.push_back('\n');
        at = end + kPemEnd.size();
    }
}

#if defined(_WIN32)
std::string base64(const unsigned char* data, std::size_t size) {
    static const char kDigits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (std::size_t i = 0; i < size; i += 3) {
        const unsigned v = (data[i] << 16) | (i + 1 < size ? data[i + 1] << 8 : 0) | (i + 2 < size ? data[i + 2] : 0);
        out.push_back(kDigits[(v >> 18) & 63]);
        out.push_back(kDigits[(v >> 12) & 63]);
        out.push_back(i + 1 < size ? kDigits[(v >> 6) & 63] : '=');
        out.push_back(i + 2 < size ? kDigits[v & 63] : '=');
    }
    return out;
}
#endif

// The trusted roots for wss:// in a form the TLS layer takes (a file path or PEM text), empty when none is found:
// TLS without them fails ("No CA chain"), it never connects unverified. Linux and BSD keep a bundle file, macOS
// /etc/ssl/cert.pem; Android keeps one file a certificate (the updatable store of Android 14 first), Windows its
// ROOT store, both gathered into PEM text once.
const std::string& system_ca() {
    static const std::string ca = [] {
        std::error_code ec;
        static const char* const kFiles[] = {"/etc/ssl/certs/ca-certificates.crt", "/etc/pki/tls/certs/ca-bundle.crt",
                                             "/etc/ssl/cert.pem", "/etc/ssl/ca-bundle.pem"};
        for (const char* p : kFiles) {
            if (std::filesystem::is_regular_file(p, ec)) return std::string(p);
        }
        std::string pem;
        static const char* const kDirs[] = {"/apex/com.android.conscrypt/cacerts", "/system/etc/security/cacerts"};
        for (const char* d : kDirs) {
            if (!std::filesystem::is_directory(d, ec)) continue;
            for (const auto& e : std::filesystem::directory_iterator(d, ec)) {
                std::ifstream in(e.path(), std::ios::binary);
                std::stringstream text;
                text << in.rdbuf();
                append_pem_blocks(text.str(), pem);
            }
            if (!pem.empty()) break;
        }
#if defined(_WIN32)
        if (HCERTSTORE store = CertOpenSystemStoreW(0, L"ROOT")) {
            for (PCCERT_CONTEXT c = CertEnumCertificatesInStore(store, nullptr); c != nullptr;
                 c = CertEnumCertificatesInStore(store, c)) {
                pem.append(kPemBegin);
                pem.push_back('\n');
                const std::string b64 = base64(c->pbCertEncoded, c->cbCertEncoded);
                for (std::size_t i = 0; i < b64.size(); i += 64) pem.append(b64.substr(i, 64)).push_back('\n');
                pem.append(kPemEnd);
                pem.push_back('\n');
            }
            CertCloseStore(store, 0);
        }
#endif
        return pem;
    }();
    return ca;
}

}  // namespace

std::shared_ptr<SignalSocket> SignalSocket::connect(const std::string& url) {
    rtc::WebSocket::Configuration config;
    config.maxMessageSize = kMaxText;
    config.connectionTimeout = std::chrono::milliseconds(10000);
    if (url.rfind("wss://", 0) == 0) {
        const std::string& ca = system_ca();
        if (!ca.empty()) config.caCertificatePemFile = ca;
    }
    try {
        auto ws = std::make_shared<rtc::WebSocket>(config);
        auto socket = std::make_shared<RtcSocket>(ws, false);
        socket->hook();
        ws->open(url);
        return socket;
    } catch (const std::exception&) {
        return nullptr;
    }
}

std::unique_ptr<SignalServer> SignalServer::listen(std::uint16_t port, const std::string& bind_address) {
    rtc::WebSocketServer::Configuration config;
    config.port = port;
    config.maxMessageSize = kMaxText;
    config.connectionTimeout = std::chrono::milliseconds(10000);
    if (!bind_address.empty()) config.bindAddress = bind_address;
    try {
        return std::make_unique<RtcServer>(config);
    } catch (const std::exception&) {
        return nullptr;
    }
}

#else

std::shared_ptr<SignalSocket> SignalSocket::connect(const std::string&) { return nullptr; }
std::unique_ptr<SignalServer> SignalServer::listen(std::uint16_t, const std::string&) { return nullptr; }

#endif

}  // namespace sh::net
