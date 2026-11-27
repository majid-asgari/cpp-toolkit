
#include <atomic>
#include <iostream>
#include <thread>
#include <vector>
#include "LockFreeQueue.hpp"
#include "LockFreeQueue2.hpp"
#include "LockFreeQueue3.hpp"

// Include LockFreeQueue above.

int lockFreev2(){
    LockFreeQueue2<int, 1024> queue;
    auto threadCount = 20;

    std::thread producer([&]() {
        for (int i = 0; i < threadCount; ++i) {
            while (!queue.push(i)) {
                std::this_thread::yield();
            }
        }
    });

    std::thread consumer([&]() {
        int value;

        for (int i = 0; i < threadCount; ++i) {
            while (!queue.pop(value)) {
                std::this_thread::yield();
            }

            std::cout << "Received: " << value << '\n';
        }
    });

    producer.join();
    consumer.join();
    return 0;
}

int lockFree1(){
    LockFreeQueue<int, 1024> queue;

    constexpr int PRODUCERS = 4;
    constexpr int CONSUMERS = 4;
    constexpr int ITEMS_PER_PRODUCER = 10000;

    std::atomic<int> consumed{0};

    std::vector<std::jthread> producers;
    std::vector<std::jthread> consumers;

    for (int i = 0; i < CONSUMERS; ++i) {
        consumers.emplace_back([&]() {
            while (consumed.load(std::memory_order_relaxed)
                   < PRODUCERS * ITEMS_PER_PRODUCER) {

                if (auto item = queue.try_pop()) {
                    consumed.fetch_add(
                        1, std::memory_order_relaxed);
                } else {
                    std::this_thread::yield();
                }
            }
        });
    }

    for (int i = 0; i < PRODUCERS; ++i) {
        producers.emplace_back([&, i]() {
            for (int j = 0; j < ITEMS_PER_PRODUCER; ++j) {
                const int value =
                    i * ITEMS_PER_PRODUCER + j;

                while (!queue.try_push(value)) {
                    std::this_thread::yield();
                }
            }
        });
    }

    // Explicitly join producers first.
    for (auto& t : producers) {
        t.join();
    }

    for (auto& t : consumers) {
        t.join();
    }

    std::cout << "Consumed: " << consumed.load() << '\n';
    return 0;
}

// LockFreeQueue3: blocking push/pop, so no manual spin loops,
// plus a drain-everything bulk pop.
int lockFreev3(){
    LockFreeQueue3<int, 1024> queue;

    constexpr int PRODUCERS = 4;
    constexpr int CONSUMERS = 4;
    constexpr int ITEMS_PER_PRODUCER = 10000;
    constexpr int TOTAL = PRODUCERS * ITEMS_PER_PRODUCER;

    std::atomic<int> consumed{0};

    std::vector<std::jthread> producers;
    std::vector<std::jthread> consumers;

    for (int i = 0; i < CONSUMERS; ++i) {
        consumers.emplace_back([&]() {
            // try_pop, not pop: with a shared "how many left" counter a
            // blocking pop can wait forever for an item nobody will send.
            while (consumed.load(std::memory_order_relaxed) < TOTAL) {
                if (auto item = queue.try_pop()) {
                    consumed.fetch_add(1, std::memory_order_relaxed);
                } else {
                    std::this_thread::yield();
                }
            }
        });
    }

    for (int i = 0; i < PRODUCERS; ++i) {
        producers.emplace_back([&, i]() {
            for (int j = 0; j < ITEMS_PER_PRODUCER; ++j) {
                const int value = i * ITEMS_PER_PRODUCER + j;

                // Blocks until there is room.
                queue.push(value);
            }
        });
    }

    for (auto& t : producers) {
        t.join();
    }

    for (auto& t : consumers) {
        t.join();
    }

    std::cout << "Consumed (v3): " << consumed.load() << '\n';

    // Blocking push/pop with a known item count: producer pushes exactly
    // N, consumer pops exactly N, so neither side can wait forever.
    {
        constexpr int N = 100;
        LockFreeQueue3<int, 8> small;

        std::jthread producer([&small]() {
            for (int i = 0; i < N; ++i) {
                small.push(i);  // blocks while the queue is full
            }
        });

        long long sum = 0;
        for (int i = 0; i < N; ++i) {
            int value = 0;
            small.pop(value);  // blocks while the queue is empty
            sum += value;
        }

        producer.join();
        std::cout << "Blocking push/pop sum: " << sum << '\n';
    }

    // Bulk pop: drain whatever is left in one shot.
    LockFreeQueue3<int, 16> batch;
    for (int i = 0; i < 5; ++i) {
        batch.try_push(i);
    }

    const auto all = batch.pop_all();
    std::cout << "Drained " << all.size() << " items\n";

    return 0;
}

int main() {
    lockFree1();
    lockFreev2();
    lockFreev3();
    return 0;
}
