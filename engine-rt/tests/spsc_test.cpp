#include "rt/spsc_queue.hpp"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <thread>

int main() {
    auto q = std::make_unique<f0craft::rt::SpscQueue<std::uint64_t, 1024>>();
    std::uint64_t v;
    assert(!q->pop(v));
    for (std::uint64_t i = 0; i < 1024; ++i) assert(q->push(i));
    assert(!q->push(9999));  // full
    for (std::uint64_t i = 0; i < 1024; ++i) assert(q->pop(v) && v == i);
    assert(!q->pop(v));

    constexpr std::uint64_t N = 5'000'000;
    std::thread producer([&] { for (std::uint64_t i = 0; i < N; ++i) while (!q->push(i)) {} });
    for (std::uint64_t expect = 0; expect < N;)
        if (q->pop(v)) { assert(v == expect); ++expect; }
    producer.join();
    std::puts("spsc_test: ok");
}
