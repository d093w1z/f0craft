#include "net/ws_server.hpp"

#include <cassert>
#include <cstdio>

using namespace f0craft::net;

int main() {
    // RFC 6455 §1.3 worked example.
    assert(websocket_accept_key("dGhlIHNhbXBsZSBub25jZQ==") == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");

    assert(origin_allowed("http://localhost:5173"));
    assert(origin_allowed("http://127.0.0.1:8000"));
    assert(origin_allowed("https://localhost"));
    assert(!origin_allowed("http://localhost.evil.com"));
    assert(!origin_allowed("http://127.0.0.1.evil.com:80"));
    assert(!origin_allowed("http://localhost:80@evil.com"));
    assert(!origin_allowed("https://example.com"));
    assert(!origin_allowed("null"));  // file:// pages
    std::puts("ws_server_test ok");
}
