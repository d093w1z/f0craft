#include "net/ws_server.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <stdexcept>

namespace f0craft::net {

namespace {

constexpr std::size_t kMaxMessage = 1024 * 1024;  // start_jam carries the notes to play and to expect: some 30 bytes each
constexpr std::size_t kMaxHeader = 8 * 1024;
constexpr std::size_t kMaxBacklog = 64 * 1024 * 1024;  // unsent bytes before a client counts as stalled; a long take is several MB

std::array<std::uint8_t, 20> sha1(std::string_view msg) {
    std::uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    std::string m(msg);
    const std::uint64_t bits = std::uint64_t(msg.size()) * 8;
    m += char(0x80);
    while (m.size() % 64 != 56) m += char(0);
    for (int i = 7; i >= 0; --i) m += char(bits >> (8 * i));
    auto rol = [](std::uint32_t x, int n) { return (x << n) | (x >> (32 - n)); };
    for (std::size_t off = 0; off < m.size(); off += 64) {
        std::uint32_t w[80];
        for (int i = 0; i < 16; ++i)
            w[i] = std::uint32_t(std::uint8_t(m[off + 4 * i])) << 24 | std::uint32_t(std::uint8_t(m[off + 4 * i + 1])) << 16 |
                   std::uint32_t(std::uint8_t(m[off + 4 * i + 2])) << 8 | std::uint32_t(std::uint8_t(m[off + 4 * i + 3]));
        for (int i = 16; i < 80; ++i) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; ++i) {
            std::uint32_t f, k;
            if (i < 20) f = (b & c) | (~b & d), k = 0x5A827999;
            else if (i < 40) f = b ^ c ^ d, k = 0x6ED9EBA1;
            else if (i < 60) f = (b & c) | (b & d) | (c & d), k = 0x8F1BBCDC;
            else f = b ^ c ^ d, k = 0xCA62C1D6;
            const std::uint32_t t = rol(a, 5) + f + e + k + w[i];
            e = d, d = c, c = rol(b, 30), b = a, a = t;
        }
        h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e;
    }
    std::array<std::uint8_t, 20> out;
    for (int i = 0; i < 20; ++i) out[i] = std::uint8_t(h[i / 4] >> (24 - 8 * (i % 4)));
    return out;
}

std::string base64(const std::uint8_t* p, std::size_t n) {
    static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (std::size_t i = 0; i < n; i += 3) {
        const std::uint32_t v = std::uint32_t(p[i]) << 16 | (i + 1 < n ? std::uint32_t(p[i + 1]) << 8 : 0) |
                                (i + 2 < n ? p[i + 2] : 0);
        out += t[v >> 18 & 63];
        out += t[v >> 12 & 63];
        out += i + 1 < n ? t[v >> 6 & 63] : '=';
        out += i + 2 < n ? t[v & 63] : '=';
    }
    return out;
}

// Value of an HTTP header (case-insensitive name), or empty.
std::string header(std::string_view req, std::string_view name) {
    std::size_t pos = req.find("\r\n");
    while (pos != std::string_view::npos && pos + 2 < req.size()) {
        const auto start = pos + 2, end = req.find("\r\n", start);
        const auto line = req.substr(start, end - start);
        const auto colon = line.find(':');
        if (colon == name.size() &&
            std::equal(name.begin(), name.end(), line.begin(), [](char a, char b) { return std::tolower(a) == std::tolower(b); })) {
            auto v = line.substr(colon + 1);
            while (!v.empty() && v.front() == ' ') v.remove_prefix(1);
            while (!v.empty() && v.back() == ' ') v.remove_suffix(1);
            return std::string(v);
        }
        pos = end;
    }
    return {};
}

}  // namespace

std::string websocket_accept_key(std::string_view client_key) {
    const auto d = sha1(std::string(client_key) + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11");
    return base64(d.data(), d.size());
}

bool origin_allowed(std::string_view origin) {
    for (std::string_view scheme : {"http://", "https://"}) {
        if (!origin.starts_with(scheme)) continue;
        auto host = origin.substr(scheme.size());
        host = host.substr(0, host.find(':'));
        if (host == "localhost" || host == "127.0.0.1") {
            const auto rest = origin.substr(scheme.size() + host.size());
            return rest.empty() || (rest[0] == ':' && rest.size() > 1 &&
                                    std::all_of(rest.begin() + 1, rest.end(), [](char c) { return std::isdigit(c); }));
        }
    }
    return false;
}

WsServer::WsServer(std::uint16_t port, std::string path) : path_(std::move(path)) {
    listen_fd_ = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (listen_fd_ < 0) throw std::runtime_error("socket() failed");
    int one = 1;
    setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof addr) || listen(listen_fd_, 8)) {
        close(listen_fd_);
        throw std::runtime_error("cannot listen on 127.0.0.1:" + std::to_string(port) + ": " + std::strerror(errno));
    }
}

WsServer::~WsServer() {
    for (auto& c : clients_) close(c.fd);
    if (listen_fd_ >= 0) close(listen_fd_);
}

std::size_t WsServer::clients() const {
    return std::size_t(std::count_if(clients_.begin(), clients_.end(), [](const Client& c) { return c.open; }));
}

void WsServer::poll(int timeout_ms, const std::function<void(std::string_view)>& on_message) {
    std::vector<pollfd> fds{{listen_fd_, POLLIN, 0}};
    for (auto& c : clients_) fds.push_back({c.fd, short(POLLIN | (c.out.empty() ? 0 : POLLOUT)), 0});
    if (::poll(fds.data(), fds.size(), timeout_ms) <= 0) return;

    if (fds[0].revents & POLLIN) {
        while (true) {
            const int fd = accept4(listen_fd_, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
            if (fd < 0) break;
            int one = 1;
            setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);  // small frames, send now
            clients_.push_back(Client{.fd = fd});
        }
    }
    for (std::size_t i = 1; i < fds.size(); ++i) {
        auto& c = clients_[i - 1];
        if (fds[i].revents & POLLOUT) flush(c);
        if (c.fd < 0 || !(fds[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
        char buf[4096];
        while (true) {
            const auto n = recv(c.fd, buf, sizeof buf, 0);
            if (n > 0) {
                c.in.append(buf, std::size_t(n));
                continue;
            }
            if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) drop(c);
            break;
        }
        if (c.fd < 0) continue;
        if (!c.open) handshake(c);
        if (c.open) read_frames(c, on_message);
    }
    std::erase_if(clients_, [](const Client& c) { return c.fd < 0; });
}

void WsServer::handshake(Client& c) {
    const auto end = c.in.find("\r\n\r\n");
    if (end == std::string::npos) {
        if (c.in.size() > kMaxHeader) drop(c);
        return;
    }
    const std::string req = c.in.substr(0, end + 4);
    c.in.erase(0, end + 4);
    const auto key = header(req, "Sec-WebSocket-Key");
    const auto origin = header(req, "Origin");
    std::string resp;
    if (!req.starts_with("GET " + path_ + " ") && !req.starts_with("GET " + path_ + "?")) {
        resp = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n";
    } else if (key.empty()) {
        resp = "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\n\r\n";
    } else if (!origin.empty() && !origin_allowed(origin)) {
        resp = "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\n\r\n";
    } else {
        resp = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
               "Sec-WebSocket-Accept: " + websocket_accept_key(key) + "\r\n\r\n";
        c.open = true;
    }
    send(c.fd, resp.data(), resp.size(), MSG_NOSIGNAL);
    if (!c.open) drop(c);
}

void WsServer::read_frames(Client& c, const std::function<void(std::string_view)>& on_message) {
    while (c.fd >= 0 && c.in.size() >= 2) {
        const auto* p = reinterpret_cast<const std::uint8_t*>(c.in.data());
        const bool fin = p[0] & 0x80, masked = p[1] & 0x80;
        const std::uint8_t op = p[0] & 0x0F;
        std::uint64_t len = p[1] & 0x7F;
        std::size_t hdr = 2;
        if (len == 126) {
            if (c.in.size() < 4) return;
            len = std::uint64_t(p[2]) << 8 | p[3];
            hdr = 4;
        } else if (len == 127) {
            if (c.in.size() < 10) return;
            len = 0;
            for (int i = 0; i < 8; ++i) len = len << 8 | p[2 + i];
            hdr = 10;
        }
        if (!masked || !fin || len > kMaxMessage) {  // clients must mask; no fragmentation
            drop(c);
            return;
        }
        if (c.in.size() < hdr + 4 + len) return;
        const std::uint8_t* mask = p + hdr;
        std::string payload(c.in, hdr + 4, len);
        for (std::size_t i = 0; i < payload.size(); ++i) payload[i] = char(payload[i] ^ mask[i % 4]);
        c.in.erase(0, hdr + 4 + len);
        if (op == 0x1) on_message(payload);
        else if (op == 0x9) send_frame(c, 0xA, payload);
        else if (op == 0x8) {
            send_frame(c, 0x8, {});
            drop(c);
        }
    }
}

bool WsServer::send_frame(Client& c, std::uint8_t opcode, std::string_view payload) {
    std::string f;
    f += char(0x80 | opcode);
    if (payload.size() < 126) {
        f += char(payload.size());
    } else if (payload.size() <= 0xFFFF) {
        f += char(126);
        f += char(payload.size() >> 8);
        f += char(payload.size() & 0xFF);
    } else {
        f += char(127);
        for (int i = 7; i >= 0; --i) f += char(std::uint64_t(payload.size()) >> (8 * i));
    }
    f += payload;
    c.out += f;
    return flush(c);
}

bool WsServer::flush(Client& c) {
    while (!c.out.empty()) {
        const auto n = send(c.fd, c.out.data(), c.out.size(), MSG_NOSIGNAL);
        if (n > 0) {
            c.out.erase(0, std::size_t(n));
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            break;  // the rest goes out when poll() reports the socket writable
        } else {
            drop(c);
            return false;
        }
    }
    if (c.out.size() > kMaxBacklog) {  // a stalled tab must not back up the stream
        drop(c);
        return false;
    }
    return true;
}

void WsServer::broadcast(std::string_view text) {
    for (auto& c : clients_)
        if (c.open && c.fd >= 0) send_frame(c, 0x1, text);
    std::erase_if(clients_, [](const Client& c) { return c.fd < 0; });
}

void WsServer::drop(Client& c) {
    if (c.fd >= 0) close(c.fd);
    c.fd = -1;
    c.open = false;
}

}  // namespace f0craft::net
