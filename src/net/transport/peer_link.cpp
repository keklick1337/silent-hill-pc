// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/transport/peer_link.h"

#include <chrono>
#include <mutex>
#include <set>
#include <string_view>

#include "formats/common/json.h"

#if SH_HAVE_DATACHANNEL
#include <rtc/rtc.hpp>
#endif

namespace sh::net {

#if SH_HAVE_DATACHANNEL

namespace {

std::uint64_t now_ms() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

std::string signal_text(const char* type, const std::string& key, const std::string& value,
                        const std::string& mid = {}) {
    sh::json::Value v = sh::json::Value::empty_object();
    v.set("t", sh::json::Value::from_string(type));
    v.set(key, sh::json::Value::from_string(value));
    if (!mid.empty()) v.set("mid", sh::json::Value::from_string(mid));
    return sh::json::write(v);
}

std::string fingerprint_text(const rtc::CertificateFingerprint& f) {
    if (f.value.empty()) return {};
    return rtc::CertificateFingerprint::AlgorithmIdentifier(f.algorithm) + " " + f.value;
}

// "candidate:... typ relay ..." (with or without the "a=" of an SDP line).
bool relayed_candidate(std::string_view line) { return line.find(" typ relay") != std::string_view::npos; }

// The address and port of a candidate line ("candidate:<foundation> <component> <transport> <priority> <address>
// <port> typ ..."), empty when the line has fewer fields.
std::string candidate_endpoint(std::string_view line) {
    std::string_view fields[6];
    int n = 0;
    std::size_t at = 0;
    while (n < 6 && at < line.size()) {
        while (at < line.size() && (line[at] == ' ' || line[at] == '\r' || line[at] == '\n')) ++at;
        std::size_t end = at;
        while (end < line.size() && line[end] != ' ' && line[end] != '\r' && line[end] != '\n') ++end;
        if (end > at) fields[n++] = line.substr(at, end - at);
        at = end;
    }
    if (n < 6) return {};
    return std::string(fields[4]) + " " + std::string(fields[5]);
}

// libdatachannel's relay policy only holds back the candidates it trickles; the description and the other side's
// candidates may still name host addresses. Forced relay drops every other candidate on the way out and on the way in,
// so the only pairs left run through the TURN server.
std::string relay_lines_only(const std::string& sdp) {
    std::string out;
    out.reserve(sdp.size());
    std::size_t at = 0;
    while (at < sdp.size()) {
        std::size_t end = sdp.find('\n', at);
        end = end == std::string::npos ? sdp.size() : end + 1;
        const std::string_view line(sdp.data() + at, end - at);
        if (!line.starts_with("a=candidate:") || relayed_candidate(line)) out.append(line);
        at = end;
    }
    return out;
}

constexpr std::size_t kMaxUnreliableWaiting = 4096;
constexpr std::size_t kMaxReliableWaiting = 64u * 1024u * 1024u;

class RtcLink final : public PeerLink, public std::enable_shared_from_this<RtcLink> {
public:
    RtcLink(const IceSettings& ice, bool offerer, std::function<void(std::string)> out, NetemSettings netem)
        : offerer_(offerer),
          relayed_candidates_only_(ice.relay_only || ice.block_direct),
          out_(std::move(out)),
          netem_(netem, static_cast<std::uint32_t>(now_ms())) {
        rtc::Configuration config;
        // A server whose address does not parse (a typing error in the settings) is left out; the others work.
        for (const std::string& s : ice.stun) {
            try {
                config.iceServers.emplace_back(s);
            } catch (const std::exception&) {
            }
        }
        for (const TurnServer& t : ice.turn) {
            try {
                rtc::IceServer server(t.url);
                server.username = t.username;
                server.password = t.credential;
                config.iceServers.push_back(server);
            } catch (const std::exception&) {
            }
        }
        if (ice.relay_only) config.iceTransportPolicy = rtc::TransportPolicy::Relay;
        if (!ice.bind_address.empty()) config.bindAddress = ice.bind_address;
        if (ice.port_begin != 0) {
            config.portRangeBegin = ice.port_begin;
            config.portRangeEnd = ice.port_end != 0 ? ice.port_end : ice.port_begin;
        }
        config.disableAutoNegotiation = true;
        pc_ = std::make_shared<rtc::PeerConnection>(config);
    }

    void start() {
        std::weak_ptr<RtcLink> weak = shared_from_this();
        pc_->onLocalDescription([weak](rtc::Description d) {
            auto self = weak.lock();
            if (!self) return;
            const std::string sdp = self->relayed_candidates_only_ ? relay_lines_only(std::string(d)) : std::string(d);
            self->out_(signal_text(d.typeString().c_str(), "sdp", sdp));
        });
        pc_->onLocalCandidate([weak](rtc::Candidate c) {
            auto self = weak.lock();
            if (!self || (self->relayed_candidates_only_ && !relayed_candidate(c.candidate()))) return;
            self->out_(signal_text("cand", "c", c.candidate(), c.mid()));
        });
        pc_->onStateChange([weak](rtc::PeerConnection::State s) {
            auto self = weak.lock();
            if (!self) return;
            std::lock_guard<std::mutex> lock(self->mutex_);
            if (s == rtc::PeerConnection::State::Failed) self->state_ = State::Failed;
            if (s == rtc::PeerConnection::State::Closed || s == rtc::PeerConnection::State::Disconnected) {
                if (self->state_ != State::Failed) self->state_ = State::Closed;
            }
        });
        // Negotiated channels with fixed ids: both sides make the same two, nothing is announced in band.
        rtc::DataChannelInit reliable;
        reliable.negotiated = true;
        reliable.id = 0;
        rtc::DataChannelInit unreliable;
        unreliable.negotiated = true;
        unreliable.id = 1;
        unreliable.reliability.unordered = true;
        unreliable.reliability.maxRetransmits = 0;
        reliable_ = pc_->createDataChannel("reliable", reliable);
        unreliable_ = pc_->createDataChannel("unreliable", unreliable);
        hook(reliable_, true);
        hook(unreliable_, false);
        if (offerer_) pc_->setLocalDescription(rtc::Description::Type::Offer);
    }

    bool signal_in(const std::string& text) override {
        const sh::Result<sh::json::Value> parsed = sh::json::parse(text);
        if (!parsed || !parsed.value().is_object()) return false;
        const sh::json::Value& v = parsed.value();
        const sh::json::Value* t = v.find("t");
        if (t == nullptr || !t->is_string()) return false;
        try {
            if (t->string() == "offer" || t->string() == "answer") {
                const sh::json::Value* sdp = v.find("sdp");
                if (sdp == nullptr || !sdp->is_string() || sdp->string().size() > 64 * 1024) return false;
                if ((t->string() == "offer") == offerer_) return false;
                const std::string text = relayed_candidates_only_ ? relay_lines_only(sdp->string()) : sdp->string();
                note_remote_relays(text);
                pc_->setRemoteDescription(rtc::Description(text, t->string()));
                if (!offerer_) pc_->setLocalDescription(rtc::Description::Type::Answer);
                return true;
            }
            if (t->string() == "cand") {
                const sh::json::Value* c = v.find("c");
                const sh::json::Value* mid = v.find("mid");
                if (c == nullptr || !c->is_string() || c->string().size() > 1024) return false;
                if (relayed_candidates_only_ && !relayed_candidate(c->string())) return true;  // dropped, not malformed
                note_remote_relays(c->string());
                pc_->addRemoteCandidate(
                    rtc::Candidate(c->string(), mid != nullptr && mid->is_string() ? mid->string() : "0"));
                return true;
            }
        } catch (const std::exception&) {
            return false;
        }
        return false;
    }

    bool send(bool reliable, const std::vector<std::uint8_t>& bytes) override {
        const std::shared_ptr<rtc::DataChannel>& dc = reliable ? reliable_ : unreliable_;
        if (!dc || !dc->isOpen()) return false;
        try {
            dc->send(reinterpret_cast<const std::byte*>(bytes.data()), bytes.size());
        } catch (const std::exception&) {
            return false;
        }
        return true;
    }

    std::size_t buffered() const override { return reliable_ && reliable_->isOpen() ? reliable_->bufferedAmount() : 0; }

    std::vector<LinkMessage> take() override {
        std::lock_guard<std::mutex> lock(mutex_);
        unreliable_waiting_ = 0;
        if (state_ != State::Closed || reliable_waiting_ <= kMaxReliableWaiting) reliable_waiting_ = 0;
        if (!netem_.settings().active()) {
            std::vector<LinkMessage> out;
            out.swap(inbox_);
            return out;
        }
        for (LinkMessage& m : inbox_) {
            const bool reliable = m.reliable;
            netem_.push(std::move(m), reliable, now_ms());
        }
        inbox_.clear();
        return netem_.take(now_ms());
    }

    State state() const override {
        std::lock_guard<std::mutex> lock(mutex_);
        return state_;
    }

    std::string local_fingerprint() const override {
        const std::optional<rtc::Description> d = pc_->localDescription();
        if (!d) return {};
        const std::optional<rtc::CertificateFingerprint> f = d->fingerprint();
        return f ? fingerprint_text(*f) : std::string();
    }

    std::string remote_fingerprint() const override { return fingerprint_text(pc_->remoteFingerprint()); }

    std::string path() const override {
        rtc::Candidate local, remote;
        if (!pc_->getSelectedCandidatePair(&local, &remote)) return {};
        if (local.type() == rtc::Candidate::Type::Relayed || remote.type() == rtc::Candidate::Type::Relayed) {
            const rtc::Candidate& relay = local.type() == rtc::Candidate::Type::Relayed ? local : remote;
            // The port tells two relays on one address apart (and shows which one a renewed link took).
            const std::optional<std::uint16_t> port = relay.port();
            return "relay " + relay.address().value_or("?") + (port ? ":" + std::to_string(*port) : std::string());
        }
        // A check that came in through the other side's TURN allocation makes its relayed address a peer-reflexive
        // candidate here (when it beats the signalled one): what is sent to it still runs through that relay.
        const std::optional<std::string> address = remote.address();
        const std::optional<std::uint16_t> port = remote.port();
        if (address && port) {
            std::lock_guard<std::mutex> lock(mutex_);
            if (remote_relays_.count(*address + " " + std::to_string(*port)) != 0) {
                return "relay " + *address + ":" + std::to_string(*port);
            }
        }
        return "direct";
    }

    void close() override {
        try {
            if (reliable_) reliable_->close();
            if (unreliable_) unreliable_->close();
            pc_->close();
        } catch (const std::exception&) {
        }
        std::lock_guard<std::mutex> lock(mutex_);
        if (state_ != State::Failed) state_ = State::Closed;
    }

    ~RtcLink() override {
        // The callbacks hold only weak references; clearing them stops calls into a link that is going away.
        if (reliable_) reliable_->resetCallbacks();
        if (unreliable_) unreliable_->resetCallbacks();
        pc_->resetCallbacks();
        pc_->close();
    }

private:
    // The relayed addresses the other side announced, from a description or a single candidate line.
    void note_remote_relays(std::string_view text) {
        std::lock_guard<std::mutex> lock(mutex_);
        std::size_t at = 0;
        while (at < text.size()) {
            std::size_t end = text.find('\n', at);
            end = end == std::string_view::npos ? text.size() : end + 1;
            std::string_view line = text.substr(at, end - at);
            if (line.starts_with("a=")) line.remove_prefix(2);
            if (line.starts_with("candidate:") && relayed_candidate(line)) {
                if (std::string e = candidate_endpoint(line); !e.empty()) remote_relays_.insert(std::move(e));
            }
            at = end;
        }
    }

    void hook(const std::shared_ptr<rtc::DataChannel>& dc, bool reliable) {
        std::weak_ptr<RtcLink> weak = shared_from_this();
        dc->onOpen([weak] {
            auto self = weak.lock();
            if (!self) return;
            std::lock_guard<std::mutex> lock(self->mutex_);
            if (++self->open_channels_ == 2 && self->state_ == State::Connecting) self->state_ = State::Open;
        });
        dc->onClosed([weak] {
            auto self = weak.lock();
            if (!self) return;
            std::lock_guard<std::mutex> lock(self->mutex_);
            if (self->state_ != State::Failed) self->state_ = State::Closed;
        });
        dc->onMessage(
            [weak, reliable](rtc::binary data) {
                auto self = weak.lock();
                if (!self) return;
                const std::size_t limit = reliable ? (256u * 1024u) : 4096u;
                if (data.size() > limit) return;
                LinkMessage m;
                m.reliable = reliable;
                m.bytes.resize(data.size());
                for (std::size_t i = 0; i < data.size(); ++i) m.bytes[i] = static_cast<std::uint8_t>(data[i]);
                std::lock_guard<std::mutex> lock(self->mutex_);
                // A peer that floods faster than the game takes (or a game that stands in a long load) is not kept
                // up with: states are dropped, a new one follows. A lost reliable message would be missed for good,
                // so past a limit of their own the link ends and its successor carries them again.
                if (!reliable) {
                    if (self->unreliable_waiting_ >= kMaxUnreliableWaiting) return;
                    ++self->unreliable_waiting_;
                } else if ((self->reliable_waiting_ += m.bytes.size()) > kMaxReliableWaiting) {
                    if (self->state_ != State::Failed) self->state_ = State::Closed;
                    return;
                }
                self->inbox_.push_back(std::move(m));
            },
            [](rtc::string) {});
    }

    bool offerer_;
    bool relayed_candidates_only_ = false;
    std::function<void(std::string)> out_;
    std::shared_ptr<rtc::PeerConnection> pc_;
    std::shared_ptr<rtc::DataChannel> reliable_;
    std::shared_ptr<rtc::DataChannel> unreliable_;
    mutable std::mutex mutex_;
    State state_ = State::Connecting;
    int open_channels_ = 0;
    std::vector<LinkMessage> inbox_;
    std::size_t unreliable_waiting_ = 0;   // messages in the inbox
    std::size_t reliable_waiting_ = 0;     // bytes in the inbox
    std::set<std::string> remote_relays_;  // "<address> <port>"
    Netem<LinkMessage> netem_;
};

}  // namespace

std::shared_ptr<PeerLink> PeerLink::create(const IceSettings& ice, bool offerer,
                                           std::function<void(std::string)> signal_out, NetemSettings netem) {
    auto link = std::make_shared<RtcLink>(ice, offerer, std::move(signal_out), netem);
    link->start();
    return link;
}

bool transport_available() { return true; }

void set_transport_log(std::function<void(bool error, const std::string& text)> sink, bool verbose) {
    rtc::InitLogger(verbose ? rtc::LogLevel::Info : rtc::LogLevel::Warning,
                    [sink = std::move(sink)](rtc::LogLevel level, const std::string& text) {
                        sink(level <= rtc::LogLevel::Error, text);
                    });
}

#else

std::shared_ptr<PeerLink> PeerLink::create(const IceSettings&, bool, std::function<void(std::string)>, NetemSettings) {
    return nullptr;
}

bool transport_available() { return false; }

void set_transport_log(std::function<void(bool, const std::string&)>, bool) {}

#endif

}  // namespace sh::net
