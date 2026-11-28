
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <iterator>
#include <numeric>
#include <string_view>
#include <thread>
#include <vector>

#include "LockFreeQueue3.hpp"

// ------------------------------------------------------------------
// Tiny test harness: no framework, just a list of cases and a macro.
// ------------------------------------------------------------------

namespace {

int g_failures = 0;

void check(bool ok, std::string_view expr, int line) {
    if (!ok) {
        std::cerr << "  FAILED: " << expr
                  << " (line " << line << ")\n";
        ++g_failures;
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

struct TestCase {
    std::string_view name;
    void (*fn)();
};

// ------------------------------------------------------------------
// Payload types
// ------------------------------------------------------------------

// Move-only: proves the queue never copies.
struct MoveOnly {
    int value;

    explicit MoveOnly(int v) : value(v) {}
    MoveOnly(MoveOnly&&) = default;
    MoveOnly& operator=(MoveOnly&&) = default;
    MoveOnly(const MoveOnly&) = delete;
    MoveOnly& operator=(const MoveOnly&) = delete;
};

// Counts moves: proves try_visit consumes in place.
struct Tracked {
    static inline int moves = 0;
    int value;

    explicit Tracked(int v) noexcept : value(v) {}
    Tracked(Tracked&& o) noexcept : value(o.value) { ++moves; }
    Tracked& operator=(Tracked&& o) noexcept {
        value = o.value;
        ++moves;
        return *this;
    }
    Tracked(const Tracked&) = delete;
    Tracked& operator=(const Tracked&) = delete;
};

// ------------------------------------------------------------------
// Cases
// ------------------------------------------------------------------

void testPushPopRoundTrip() {
    LockFreeQueue3<int, 8> q;

    CHECK(q.empty());
    CHECK(!q.try_pop());
    CHECK(q.try_push(42));
    CHECK(q.size() == 1);

    int value = 0;
    CHECK(q.try_pop(value));
    CHECK(value == 42);
    CHECK(q.empty());
    CHECK(q.size() == 0);
}

void testFullDetection() {
    LockFreeQueue3<int, 8> q;

    for (int i = 0; i < 8; ++i) {
        CHECK(q.try_push(i));
    }

    CHECK(!q.try_push(999));  // queue is full
    CHECK(q.size() == 8);

    int value = 0;
    CHECK(q.try_pop(value));
    CHECK(value == 0);       // FIFO
    CHECK(q.try_push(999));  // room freed
}

void testFifoOrder() {
    LockFreeQueue3<int, 16> q;

    for (int i = 0; i < 10; ++i) {
        CHECK(q.try_push(i));
    }

    for (int i = 0; i < 10; ++i) {
        int value = -1;
        CHECK(q.try_pop(value));
        CHECK(value == i);
    }

    CHECK(q.empty());
}

void testMoveOnlyType() {
    LockFreeQueue3<MoveOnly, 4> q;

    CHECK(q.try_push(MoveOnly(7)));

    MoveOnly out{-1};
    CHECK(q.try_pop(out));
    CHECK(out.value == 7);

    // optional flavour
    CHECK(q.try_push(MoveOnly(9)));
    auto item = q.try_pop();
    CHECK(item.has_value());
    CHECK(item->value == 9);
}

void testPopAllToVector() {
    LockFreeQueue3<int, 16> q;

    for (int i = 0; i < 10; ++i) {
        CHECK(q.try_push(i));
    }

    const auto all = q.pop_all();

    CHECK(all.size() == 10);
    CHECK(std::accumulate(all.begin(), all.end(), 0) == 45);
    CHECK(q.empty());
    CHECK(all.front() == 0);
    CHECK(all.back() == 9);
}

void testPopAllToIterator() {
    LockFreeQueue3<int, 16> q;

    for (int i = 0; i < 5; ++i) {
        CHECK(q.try_push(i));
    }

    std::vector<int> out;
    CHECK(q.pop_all(std::back_inserter(out)) == 5);
    CHECK(out.size() == 5);
    CHECK(std::accumulate(out.begin(), out.end(), 0) == 10);
    CHECK(q.empty());
}

void testBlockingPop() {
    LockFreeQueue3<int, 4> q;

    std::jthread producer([&q]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        q.push(99);
    });

    int value = 0;
    q.pop(value);
    CHECK(value == 99);
}

void testBlockingPush() {
    LockFreeQueue3<int, 4> q;

    for (int i = 0; i < 4; ++i) {
        CHECK(q.try_push(i));
    }

    std::jthread consumer([&q]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        for (int i = 0; i < 4; ++i) {
            int tmp = 0;
            q.pop(tmp);
        }
    });

    q.push(1234);  // blocks until the consumer frees a slot
    CHECK(q.size() <= 4);
}

void testZeroCopyVisit() {
    LockFreeQueue3<Tracked, 4> q;
    Tracked::moves = 0;

    CHECK(q.try_emplace(42));
    int seen = 0;
    CHECK(q.try_visit([&](Tracked& t) { seen = t.value; }));
    CHECK(seen == 42);
    CHECK(Tracked::moves == 0);
    CHECK(q.empty());

    // try_visit on empty queue reports false.
    CHECK(!q.try_visit([&](Tracked&) { seen = -1; }));
    CHECK(seen == 42);

    // blocking variant.
    q.try_emplace(7);
    q.visit([&](Tracked& t) { seen = t.value; });
    CHECK(seen == 7);
    CHECK(Tracked::moves == 0);
    CHECK(q.empty());
}

void testSpscOrder() {
    constexpr int kItems = 50000;
    LockFreeQueue3<int, 1024> q;

    std::jthread producer([&q]() {
        for (int i = 0; i < kItems; ++i) {
            while (!q.try_push(i)) {
                std::this_thread::yield();
            }
        }
    });

    int expected = 0;
    while (expected < kItems) {
        if (auto item = q.try_pop()) {
            CHECK(*item == expected);
            ++expected;
        } else {
            std::this_thread::yield();
        }
    }

    CHECK(expected == kItems);
}

void testMpmcNoLoss() {
    constexpr int kProducers = 4;
    constexpr int kConsumers = 4;
    constexpr int kItemsPerProducer = 25000;

    LockFreeQueue3<int, 1024> q;

    std::atomic<long long> sum{0};
    std::atomic<int> consumed{0};

    std::vector<std::jthread> consumers;
    for (int i = 0; i < kConsumers; ++i) {
        consumers.emplace_back([&q, &sum, &consumed]() {
            while (consumed.load(std::memory_order_relaxed)
                   < kProducers * kItemsPerProducer) {
                if (auto item = q.try_pop()) {
                    sum.fetch_add(*item, std::memory_order_relaxed);
                    consumed.fetch_add(1, std::memory_order_relaxed);
                } else {
                    std::this_thread::yield();
                }
            }
        });
    }

    std::vector<std::jthread> producers;
    for (int i = 0; i < kProducers; ++i) {
        producers.emplace_back([&q, i]() {
            for (int j = 0; j < kItemsPerProducer; ++j) {
                const int value = i * kItemsPerProducer + j;
                while (!q.try_push(value)) {
                    std::this_thread::yield();
                }
            }
        });
    }

    for (auto& t : producers) {
        t.join();
    }
    for (auto& t : consumers) {
        t.join();
    }

    // values are i * kItemsPerProducer + j
    const long long K = kItemsPerProducer;
    const long long expected =
        K * K * kProducers * (kProducers - 1) / 2 +
        kProducers * K * (K - 1) / 2;

    CHECK(consumed.load() == kProducers * kItemsPerProducer);
    CHECK(sum.load() == expected);
}

const TestCase kTests[] = {
    {"push_pop_round_trip", testPushPopRoundTrip},
    {"full_detection", testFullDetection},
    {"fifo_order", testFifoOrder},
    {"move_only_type", testMoveOnlyType},
    {"zero_copy_visit", testZeroCopyVisit},
    {"pop_all_to_vector", testPopAllToVector},
    {"pop_all_to_iterator", testPopAllToIterator},
    {"blocking_pop", testBlockingPop},
    {"blocking_push", testBlockingPush},
    {"spsc_order", testSpscOrder},
    {"mpmc_no_loss", testMpmcNoLoss},
};

}  // namespace

int main() {
    for (const auto& test : kTests) {
        const int before = g_failures;

        std::cout << "[ RUN ] " << test.name << '\n';

        test.fn();

        std::cout << (g_failures == before ? "[  OK ] "
                                          : "[ FAIL ] ")
                  << test.name << '\n';
    }

    if (g_failures != 0) {
        std::cerr << g_failures << " check(s) failed\n";
        return 1;
    }

    std::cout << "All " << std::size(kTests)
              << " LockFreeQueue3 test cases passed\n";
    return 0;
}
