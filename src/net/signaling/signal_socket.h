// SPDX-License-Identifier: GPL-3.0-or-later
//
// The WebSockets of the signaling (docs/coop/architecture.md): the joiner's connection to a host's port for a direct
// join, the host's listening port, and the connection to a master server. Each carries JSON texts only; the game's
// traffic never goes through them. Thread-safe; the game takes what arrived on its own frame.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace sh::net {

class SignalSocket {
public:
    enum class State { Connecting, Open, Closed };

    // ws:// or wss:// (wss checks the server's certificate against the system's CA bundle where one is found).
    static std::shared_ptr<SignalSocket> connect(const std::string& url);
    virtual ~SignalSocket() = default;

    virtual bool send(const std::string& text) = 0;
    virtual std::vector<std::string> take() = 0;
    virtual State state() const = 0;
    // The peer's address as the socket sees it ("" when unknown).
    virtual std::string remote_address() const = 0;
    virtual void close() = 0;
};

class SignalServer {
public:
    // Listens on `port` (0: any free one) of `bind_address` ("" all interfaces); nullptr when the port is taken.
    static std::unique_ptr<SignalServer> listen(std::uint16_t port, const std::string& bind_address = {});
    virtual ~SignalServer() = default;
    virtual std::uint16_t port() const = 0;
    // The clients that connected since the last call.
    virtual std::vector<std::shared_ptr<SignalSocket>> take_clients() = 0;
    virtual void stop() = 0;
};

}  // namespace sh::net
