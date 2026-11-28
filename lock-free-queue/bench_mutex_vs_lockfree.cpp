
// Bounded MPMC queue benchmark: std::mutex + condition_variable
// vs LockFreeQueue3 (Vyukov). Same workload, item counts, thread counts.
//
// Build: c++ -std=c++20 -O2 -pthread bench_mutex_vs_lockfree.cpp -o bench

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>

#include <algorithm>

#include "LockFreeQueue3.hpp"

namespace {

// Bounded MPMC queue managed by one mutex + two condition variables.
class MutexQueue {
public:
    void push(int v) {
        {
            std::unique_lock<std::mutex> lk(m_);
            not_full_.wait(lk, [this] { return count_ < kCap; });
            buf_[tail_] = v;
            tail_ = (tail_ + 1) % kCap;
            ++count_;
        }
        not_empty_.notify_one();
    }

    void pop(int& out) {
        {
            std::unique_lock<std::mutex> lk(m_);
            not_empty_.wait(lk, [this] { return count_ > 0; });
            out = buf_[head_];
            head_ = (head_ + 1) % kCap;
            --count_;
        }
        not_full_.notify_one();
    }

private:
    static constexpr std::size_t kCap = 1024;
    std::mutex m_;
    std::condition_variable not_full_, not_empty_;
    std::array<int, kCap> buf_{};
    std::size_t head_ = 0, tail_ = 0, count_ = 0;
};

struct Result {
    double seconds;  // wall time for the whole exchange
    long long checksum;
};

// Producers each push `per` items; consumers each pop `per` items.
// Both sides use blocking calls: totals are known and equal
// (configs keep producer count == consumer count), so nothing hangs.
// LockFreeQueue3 blocking pop spins with backoff, MutexQueue parks
// on the condition variable — each queue runs in its natural mode.
template <typename Queue>
Result run(int producers, int consumers, long long per) {
    Queue queue;
    std::atomic<long long> sum{0};

    const auto t0 = std::chrono::steady_clock::now();

    std::vector<std::jthread> threads;
    for (int c = 0; c < consumers; ++c) {
        threads.emplace_back([&] {
            for (long long i = 0; i < per; ++i) {
                int v = 0;
                queue.pop(v);
                sum.fetch_add(v, std::memory_order_relaxed);
            }
        });
    }
    for (int p = 0; p < producers; ++p) {
        threads.emplace_back([&] {
            for (long long i = 0; i < per; ++i) {
                queue.push(static_cast<int>(i));
            }
        });
    }
    for (auto& t : threads) {
        t.join();
    }

    const auto t1 = std::chrono::steady_clock::now();
    const double secs = std::chrono::duration<double>(t1 - t0).count();

    return {secs, sum.load()};
}

}  // namespace

namespace {

// Runs `kRuns` timed exchanges, returns {median_secs, best_secs}.
template <typename Queue>
struct Stats {
    double median;
    double best;
    long long checksum;
};

template <typename Queue>
Stats<Queue> measure(int producers, int consumers, long long per,
                     int runs) {
    // Warm-up: first run skews low (page faults, cold caches).
    run<Queue>(producers, consumers, per / 10);

    std::vector<double> secs;
    long long checksum = 0;
    for (int r = 0; r < runs; ++r) {
        const Result res = run<Queue>(producers, consumers, per);
        secs.push_back(res.seconds);
        checksum = res.checksum;
    }
    std::sort(secs.begin(), secs.end());
    return {secs[secs.size() / 2], secs.front(), checksum};
}

}  // namespace

int main() {
    constexpr long long kPer = 500'000;
    constexpr int kRuns = 5;

    struct Config {
        int producers;
        int consumers;
    };
    const Config configs[] = {{1, 1}, {4, 4}};

    const unsigned hw = std::thread::hardware_concurrency();
    std::printf("mutex+condvar vs LockFreeQueue3 (Vyukov)\n"
                "payload: int (4 bytes), capacity: 1024,\n"
                "hardware threads: %u, %d runs per config,"
                " median / best reported\n\n",
                hw, kRuns);

    for (const auto& cfg : configs) {
        const long long items = kPer * cfg.producers;
        const long long ops = kPer * (cfg.producers + cfg.consumers);

        const auto mtx = measure<MutexQueue>(
            cfg.producers, cfg.consumers, kPer, kRuns);
        const auto lfq = measure<LockFreeQueue3<int, 1024>>(
            cfg.producers, cfg.consumers, kPer, kRuns);

        // One op = one push or one pop (items * 2 total).
        const double mtx_ns = mtx.median * 1e9 / ops;
        const double lfq_ns = lfq.median * 1e9 / ops;

        std::printf("%dP/%dC  %lld items, %lld ops, %d threads\n",
                    cfg.producers, cfg.consumers, items, ops,
                    cfg.producers + cfg.consumers);
        std::printf("  %-9s %9s %9s %10s\n",
                    "queue", "median", "best", "ns/op");
        std::printf("  %-9s %9.1f %9.1f %10.1f   (median / best)\n",
                    "mutex", items / mtx.median / 1e6,
                    items / mtx.best / 1e6, mtx_ns);
        std::printf("  %-9s %9.1f %9.1f %10.1f   (median / best)\n",
                    "lockfree", items / lfq.median / 1e6,
                    items / lfq.best / 1e6, lfq_ns);
        std::printf("  speedup: x%.2f (median)\n\n",
                    mtx.median / lfq.median);

        if (mtx.checksum != lfq.checksum) {
            std::printf("  CHECKSUM MISMATCH: %lld vs %lld\n",
                        mtx.checksum, lfq.checksum);
            return 1;
        }
    }
    return 0;
}
