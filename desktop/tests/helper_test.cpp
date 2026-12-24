// The helper's download, from a pretend server: one that breaks off is gone on with from where it stopped,
// a wrong checksum is refused and nothing is kept, and a half install is never used.
#include "helper.hpp"

#include <juce_core/juce_core.h>

#include <arpa/inet.h>
#include <atomic>
#include <cassert>
#include <fstream>
#include <netinet/in.h>
#include <random>
#include <sstream>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

using namespace f0craft::desk;
namespace fs = std::filesystem;

namespace {
// Serves one file, with ranges. The first answer breaks off a third of the way.
struct Server {
    std::string body;
    int sock = -1, port = 0;
    std::atomic<int> answers{0};
    std::atomic<long long> asked_from{-1};
    std::thread thread;
    explicit Server(std::string b) : body(std::move(b)) {
        sock = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET, a.sin_addr.s_addr = htonl(INADDR_LOOPBACK), a.sin_port = 0;
        assert(::bind(sock, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0 && ::listen(sock, 4) == 0);
        socklen_t n = sizeof a;
        ::getsockname(sock, reinterpret_cast<sockaddr*>(&a), &n);
        port = ntohs(a.sin_port);
        thread = std::thread([this] { serve(); });
    }
    ~Server() { ::shutdown(sock, SHUT_RDWR), ::close(sock), thread.join(); }
    std::string url() const { return "http://127.0.0.1:" + std::to_string(port) + "/uv.tar.gz"; }
    void serve() {
        for (int c; (c = ::accept(sock, nullptr, nullptr)) >= 0; ::close(c)) {
            std::string head;
            for (char ch; head.find("\r\n\r\n") == std::string::npos && ::read(c, &ch, 1) == 1;) head += static_cast<char>(std::tolower(ch));
            long long from = 0;
            if (const auto at = head.find("range: bytes="); at != std::string::npos) from = std::stoll(head.substr(at + 13));
            asked_from = from;
            const long long size = static_cast<long long>(body.size());
            std::string reply = from ? "HTTP/1.1 206 Partial Content\r\nContent-Range: bytes " + std::to_string(from) + "-" + std::to_string(size - 1) + "/" + std::to_string(size) + "\r\n"
                                     : std::string("HTTP/1.1 200 OK\r\n");
            reply += "Content-Length: " + std::to_string(size - from) + "\r\nConnection: close\r\n\r\n";
            reply += body.substr(static_cast<std::size_t>(from), answers++ == 0 ? body.size() / 3 : std::string::npos);
            for (std::size_t sent = 0; sent < reply.size();) {
                const auto n = ::send(c, reply.data() + sent, reply.size() - sent, MSG_NOSIGNAL);
                if (n <= 0) break;
                sent += static_cast<std::size_t>(n);
            }
            ::shutdown(c, SHUT_WR);
        }
    }
};
std::string read_all(const fs::path& p) { std::ifstream in(p, std::ios::binary); std::stringstream s; s << in.rdbuf(); return s.str(); }
}  // namespace

int main() {
    const fs::path dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("f0craft-helper-test-" + juce::Uuid().toString()).getFullPathName().toStdString();
    fs::create_directories(dir);
    std::ofstream(dir / "abc", std::ios::binary) << "abc";
    assert(helper::sha256(dir / "abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

    std::string body(300'000, '\0');
    std::mt19937 random(7);
    for (auto& ch : body) ch = static_cast<char>(random());
    std::ofstream(dir / "body", std::ios::binary) << body;
    Server server(body);
    const helper::File file{server.url(), helper::sha256(dir / "body"), static_cast<std::int64_t>(body.size())};
    const auto to = dir / "downloads/uv.tar.gz", part = dir / "downloads/uv.tar.gz.part";

    // Broken off: what came is kept, and nothing is used yet.
    double last = 0;
    auto error = helper::fetch(file, to, [&](double v, const std::string&) { last = v; }, {});
    assert(!error.empty());
    assert(!fs::exists(to) && fs::file_size(part) == body.size() / 3);
    assert(last > 0.3 && last < 0.4);

    // Gone on with: it asks for the rest only, and the whole file passes its checksum.
    error = helper::fetch(file, to, {}, {});
    assert(error.empty());
    assert(server.asked_from == static_cast<long long>(body.size() / 3));
    assert(read_all(to) == body && !fs::exists(part));

    // A wrong checksum: refused, and nothing of it is kept.
    auto wrong = file;
    wrong.sha256 = std::string(64, '0');
    error = helper::fetch(wrong, dir / "other.tar.gz", {}, {});
    assert(!error.empty());
    assert(!fs::exists(dir / "other.tar.gz") && !fs::exists(dir / "other.tar.gz.part"));

    // A half install is never used: the packages are there, the mark isn't.
    fs::create_directories(dir / "src/.venv/bin");
    std::ofstream(dir / "src/.venv/bin/python") << "";
    assert(!helper::ready(helper::Part::small, dir));
    std::ofstream(dir / "small.ready") << "ready\n";
    assert(helper::ready(helper::Part::small, dir) && !helper::ready(helper::Part::models, dir));

    // The zip form (uv on Windows), from the pretend server: unpacked without a shell, and the zip removed.
    std::ofstream(dir / "uv.exe", std::ios::binary) << body.substr(0, 1000);
    std::ofstream(dir / "uvx.exe", std::ios::binary) << "uvx";
    {
        juce::ZipFile::Builder zip;
        zip.addFile(juce::File(juce::String((dir / "uv.exe").string())), 9, "uv.exe");
        zip.addFile(juce::File(juce::String((dir / "uvx.exe").string())), 9, "uvx.exe");
        juce::FileOutputStream out(juce::File(juce::String((dir / "uv-made.zip").string())));
        assert(zip.writeToStream(out, nullptr));
    }
    Server zip_server(read_all(dir / "uv-made.zip"));
    const helper::File zipped{zip_server.url(), helper::sha256(dir / "uv-made.zip"), static_cast<std::int64_t>(fs::file_size(dir / "uv-made.zip"))};
    assert(!helper::fetch(zipped, dir / "downloads/uv.zip", {}, {}).empty());
    assert(helper::fetch(zipped, dir / "downloads/uv.zip", {}, {}).empty());
    assert(helper::unpack(dir, dir / "downloads/uv.zip", "uv", {}).empty());
    assert(read_all(dir / "uv/uv.exe") == body.substr(0, 1000) && read_all(dir / "uv/uvx.exe") == "uvx");
    assert(!fs::exists(dir / "downloads/uv.zip") && !fs::exists(dir / "uv.new"));

    // The pinned uv, from desktop/CMakeLists.txt: there, and its hash is 64 hex characters.
    const auto pinned = helper::pinned();
    assert(!pinned.uv.url.empty() && pinned.uv.size > 0);
    assert(pinned.uv.sha256.size() == 64 && pinned.uv.sha256.find_first_not_of("0123456789abcdef") == std::string::npos);

    helper::remove(dir);
    assert(!fs::exists(dir));
    return 0;
}
