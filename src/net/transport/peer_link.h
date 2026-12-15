// SPDX-License-Identifier: GPL-3.0-or-later
//
// One WebRTC connection to one peer (libdatachannel, no media): ICE with STUN servers and TURN relays, DTLS, and two
// data channels, "reliable" (ordered, retransmitted) and "unreliable" (unordered, never retransmitted). The side
// that joins makes the offer and the channels; the host answers.
//
// Signaling travels outside (direct WebSocket or the master server): the link hands its descriptions and candidates
// to `signal_out` and takes the peer's through signal_in(). Everything here is thread-safe; libdatachannel's threads
// only queue what arrived, and the game takes it with take() on its own frame. Nothing ever waits for the network.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "net/transport/netem.h"

namespace sh::net {

struct TurnServer {
    std::string url;  // turn:host:port?transport=udp
    std::string username;
    std::string credential;
};

struct IceSettings {
    std::vector<std::string> stun;  // stun:host:port
    std::vector<TurnServer> turn;
    bool relay_only = false;        // only TURN (testing a relay, or a player who hides his address)
    std::uint16_t port_begin = 0;   // 0: any port
    std::uint16_t port_end = 0;
    // Tests of a blocked path: every candidate is gathered, but only relayed ones are offered or taken from the peer,
    // like a firewall that lets nothing in directly.
    bool block_direct = false;
    // Tests: the one local address the ICE agent sends from ("" any), to stand for a computer whose own address is
    // not the relay's when both run on one machine.
    std::string bind_address;
};

struct LinkMessage {
    bool reliable = true;
    std::vector<std::uint8_t> bytes;
};

class PeerLink {
public:
    enum class State { Connecting, Open, Closed, Failed };

    // `signal_out` receives JSON texts for the peer ({"t":"offer"|"answer","sdp":...}, {"t":"cand",...}); it may be
    // called on any thread.
    static std::shared_ptr<PeerLink> create(const IceSettings& ice, bool offerer,
                                            std::function<void(std::string)> signal_out, NetemSettings netem = {});
    virtual ~PeerLink() = default;

    // A signaling text of the peer; false when it is not one.
    virtual bool signal_in(const std::string& text) = 0;
    // False when the channel is not open or the message is too large for it.
    virtual bool send(bool reliable, const std::vector<std::uint8_t>& bytes) = 0;
    virtual std::vector<LinkMessage> take() = 0;
    // Bytes of the reliable channel still waiting to leave: a large transfer sends only while it is small.
    virtual std::size_t buffered() const { return 0; }
    virtual State state() const = 0;
    // The DTLS certificate fingerprints ("sha-256 AB:CD:..."): ours from the local description, the peer's as DTLS
    // verified it (empty until the channels open).
    virtual std::string local_fingerprint() const = 0;
    virtual std::string remote_fingerprint() const = 0;
    // "direct" or "relay <address>:<port>" (the relayed address) once the ICE pair is chosen, else "".
    virtual std::string path() const = 0;
    virtual void close() = 0;
};

// Whether this build has the WebRTC transport (libdatachannel and Mbed TLS were found at configure time).
bool transport_available();

// The WebRTC library's own messages (a relay's error answer, a lost ICE consent, the data channels) to `sink`, from
// any thread: its errors and warnings, and its information lines too when `verbose`. `error` marks the errors. Takes
// effect for the links made after it.
void set_transport_log(std::function<void(bool error, const std::string& text)> sink, bool verbose);

}  // namespace sh::net
