// Minimal WebSocket server (RFC 6455) for the telemetry stream (spec §4.1). Runs on the IPC
// thread only; never touched by the audio callback.
//
// Scope: text frames, ping/pong, close; one path; unfragmented client messages up to 64 KB.
// Listens on 127.0.0.1 only. A browser lets any page open a socket to localhost, so a
// handshake carrying an Origin header must come from http(s)://localhost or 127.0.0.1;
// non-browser clients (no Origin) are allowed.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace f0craft::net {

class WsServer {
public:
    WsServer(std::uint16_t port, std::string path = "/stream");
    ~WsServer();
    WsServer(const WsServer&) = delete;
    WsServer& operator=(const WsServer&) = delete;

    // Wait up to timeout_ms for socket activity; accept, handshake, and deliver each complete
    // text message to on_message.
    void poll(int timeout_ms, const std::function<void(std::string_view)>& on_message);

    // Send a text frame to every open client. What the socket can't take now is buffered and
    // flushed by poll(); a client more than 64 MB behind is dropped (a stalled tab must not
    // back up the stream).
    void broadcast(std::string_view text);

    std::size_t clients() const;

private:
    struct Client {
        int fd;
        bool open = false;  // handshake done
        std::string in, out;
    };
    void handshake(Client& c);
    void read_frames(Client& c, const std::function<void(std::string_view)>& on_message);
    bool send_frame(Client& c, std::uint8_t opcode, std::string_view payload);
    bool flush(Client& c);
    void drop(Client& c);

    int listen_fd_ = -1;
    std::string path_;
    std::vector<Client> clients_;
};

// Exposed for tests.
std::string websocket_accept_key(std::string_view client_key);
bool origin_allowed(std::string_view origin);

}  // namespace f0craft::net
