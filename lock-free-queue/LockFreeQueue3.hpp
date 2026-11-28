
#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <optional>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

/// Bounded lock-free multi-producer / multi-consumer queue.
///
/// Algorithm: per-cell sequence numbers (Vyukov). A producer claims a
/// position with a CAS on its own counter, writes the item and publishes it
/// with a release store on the cell's sequence; a consumer does the mirror
/// image. No producer ever waits on another producer, so the queue is
/// lock-free (not merely lock-free-ish): the system always makes progress.
///
/// Requirements on T:
///   - nothrow move construction (items move between cells)
///   - nothrow move assignment   (only needed by pop(T&))
///   - nothrow destruction
/// Move-only types are supported. The queue never blocks a caller except in
/// the explicitly blocking push()/pop() overloads, which spin with backoff.
template <typename T, std::size_t Capacity = 1024>
class LockFreeQueue3 {
    static_assert(Capacity >= 2, "Capacity must be >= 2");
    static_assert((Capacity & (Capacity - 1)) == 0,
                  "Capacity must be a power of two");
    static_assert(std::atomic<std::size_t>::is_always_lock_free,
                  "lock-free 64-bit atomics required");

    struct Cell {
        std::atomic<std::size_t> sequence{0};
        alignas(T) std::byte storage[sizeof(T)];

        T* data() noexcept {
            return std::launder(
                reinterpret_cast<T*>(storage));
        }
    };

    std::array<Cell, Capacity> buffer_;

    alignas(64) std::atomic<std::size_t> enqueue_pos_{0};
    alignas(64) std::atomic<std::size_t> dequeue_pos_{0};

    // Claims the next free cell and constructs the item in it.
    // Returns false when the queue is full.
    template <typename... Args>
    bool push_impl(Args&&... args) noexcept {
        std::size_t pos =
            enqueue_pos_.load(std::memory_order_relaxed);

        Cell* cell;

        while (true) {
            cell = &buffer_[pos & (Capacity - 1)];

            const std::size_t seq =
                cell->sequence.load(std::memory_order_acquire);

            const auto diff =
                static_cast<std::intptr_t>(seq) -
                static_cast<std::intptr_t>(pos);

            if (diff == 0) {
                if (enqueue_pos_.compare_exchange_weak(
                        pos, pos + 1,
                        std::memory_order_relaxed)) {
                    break;
                }
            } else if (diff < 0) {
                return false; // Full
            } else {
                pos = enqueue_pos_.load(
                    std::memory_order_relaxed);
            }
        }

        std::construct_at(
            cell->data(), std::forward<Args>(args)...);

        cell->sequence.store(
            pos + 1, std::memory_order_release);

        return true;
    }

    // Claims the next published cell and hands the live item to `consume`.
    // Returns false when the queue is empty. The cell is released even if
    // `consume` throws, so a throwing consumer cannot corrupt the queue.
    template <typename Consumer>
    bool pop_impl(Consumer&& consume) {
        std::size_t pos =
            dequeue_pos_.load(std::memory_order_relaxed);

        Cell* cell;

        while (true) {
            cell = &buffer_[pos & (Capacity - 1)];

            const std::size_t seq =
                cell->sequence.load(std::memory_order_acquire);

            const auto diff =
                static_cast<std::intptr_t>(seq) -
                static_cast<std::intptr_t>(pos + 1);

            if (diff == 0) {
                if (dequeue_pos_.compare_exchange_weak(
                        pos, pos + 1,
                        std::memory_order_relaxed)) {
                    break;
                }
            } else if (diff < 0) {
                return false; // Empty
            } else {
                pos = dequeue_pos_.load(
                    std::memory_order_relaxed);
            }
        }

        T* item = cell->data();

        try {
            consume(*item);
        } catch (...) {
            std::destroy_at(item);
            cell->sequence.store(
                pos + Capacity, std::memory_order_release);
            throw;
        }

        std::destroy_at(item);

        cell->sequence.store(
            pos + Capacity, std::memory_order_release);

        return true;
    }

    static void backoff(int& spins) noexcept {
        if (++spins < 64) {
            std::this_thread::yield();
        } else {
            std::this_thread::sleep_for(
                std::chrono::microseconds(100));
        }
    }

public:
    static constexpr std::size_t capacity = Capacity;

    LockFreeQueue3() noexcept {
        for (std::size_t i = 0; i < Capacity; ++i) {
            buffer_[i].sequence.store(
                i, std::memory_order_relaxed);
        }
    }

    LockFreeQueue3(const LockFreeQueue3&) = delete;
    LockFreeQueue3& operator=(const LockFreeQueue3&) = delete;

    ~LockFreeQueue3() {
        // No concurrent access is allowed during destruction.
        while (try_pop()) {
        }
    }

    // ---------------- non-blocking ----------------

    template <typename... Args>
    bool try_emplace(Args&&... args) noexcept {
        static_assert(
            std::is_nothrow_constructible_v<T, Args&&...>,
            "T construction must be noexcept");

        return push_impl(std::forward<Args>(args)...);
    }

    bool try_push(const T& value) noexcept {
        static_assert(std::is_nothrow_copy_constructible_v<T>,
                      "T copy construction must be noexcept");

        return try_emplace(value);
    }

    bool try_push(T&& value) noexcept {
        static_assert(std::is_nothrow_move_constructible_v<T>,
                      "T move construction must be noexcept");

        return try_emplace(std::move(value));
    }

    bool try_pop(T& out) noexcept {
        static_assert(std::is_nothrow_move_assignable_v<T>,
                      "T move assignment must be noexcept");
        static_assert(std::is_nothrow_destructible_v<T>,
                      "T destruction must be noexcept");

        return pop_impl([&out](T& item) noexcept {
            out = std::move(item);
        });
    }

    std::optional<T> try_pop() noexcept {
        static_assert(std::is_nothrow_move_constructible_v<T>,
                      "T move construction must be noexcept");
        static_assert(std::is_nothrow_destructible_v<T>,
                      "T destruction must be noexcept");

        std::optional<T> result;

        if (!pop_impl([&result](T& item) noexcept {
                result.emplace(std::move(item));
            })) {
            return std::nullopt;
        }

        return std::move(result);
    }

    // Zero-copy: `f` observes the item in place, no move or copy.
    // Item is destroyed in the cell after `f` returns.
    template <typename F>
    bool try_visit(F&& f) {
        static_assert(std::is_nothrow_destructible_v<T>,
                      "T destruction must be noexcept");

        return pop_impl(std::forward<F>(f));
    }

    // Zero-copy blocking variant of try_visit.
    template <typename F>
    void visit(F&& f) {
        int spins = 0;
        while (!try_visit(std::forward<F>(f))) {
            backoff(spins);
        }
    }

    // ---------------- blocking ----------------

    template <typename... Args>
    void emplace(Args&&... args) noexcept {
        int spins = 0;
        while (!try_emplace(std::forward<Args>(args)...)) {
            backoff(spins);
        }
    }

    void push(const T& value) noexcept {
        emplace(value);
    }

    void push(T&& value) noexcept {
        emplace(std::move(value));
    }

    bool pop(T& out) noexcept {
        int spins = 0;
        while (!try_pop(out)) {
            backoff(spins);
        }
        return true;
    }

    std::optional<T> pop() noexcept {
        static_assert(std::is_nothrow_move_constructible_v<T>,
                      "T move construction must be noexcept");
        static_assert(std::is_nothrow_destructible_v<T>,
                      "T destruction must be noexcept");

        int spins = 0;
        std::optional<T> result;

        while (!pop_impl([&result](T& item) noexcept {
                result.emplace(std::move(item));
            })) {
            backoff(spins);
        }

        return std::move(result);
    }

    // ---------------- bulk ----------------

    // Drains everything currently queued into `first`.
    // Returns the number of items moved out.
    template <typename OutputIt>
    std::size_t pop_all(OutputIt first) {
        std::size_t count = 0;

        auto sink = [&](T& item) {
            *first = std::move(item);
            ++first;
            ++count;
        };

        while (pop_impl(sink)) {
        }

        return count;
    }

    // Drains everything currently queued.
    std::vector<T> pop_all() {
        std::vector<T> out;
        out.reserve(size());

        auto sink = [&](T& item) {
            out.push_back(std::move(item));
        };

        while (pop_impl(sink)) {
        }

        return out;
    }

    // ---------------- introspection ----------------

    // Approximate: exact only when no other thread touches the queue.
    std::size_t size() const noexcept {
        const std::size_t enqueued =
            enqueue_pos_.load(std::memory_order_relaxed);
        const std::size_t dequeued =
            dequeue_pos_.load(std::memory_order_relaxed);

        return enqueued - dequeued;
    }

    bool empty() const noexcept {
        return size() == 0;
    }
};
