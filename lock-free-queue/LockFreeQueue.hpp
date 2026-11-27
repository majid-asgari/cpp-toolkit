
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <optional>
#include <type_traits>
#include <utility>

template <typename T, std::size_t Capacity>
class LockFreeQueue {
    static_assert(Capacity >= 2);
    static_assert((Capacity & (Capacity - 1)) == 0,
                  "Capacity must be a power of two");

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

public:
    LockFreeQueue() noexcept {
        for (std::size_t i = 0; i < Capacity; ++i) {
            buffer_[i].sequence.store(
                i, std::memory_order_relaxed);
        }
    }

    LockFreeQueue(const LockFreeQueue&) = delete;
    LockFreeQueue& operator=(const LockFreeQueue&) = delete;

    ~LockFreeQueue() {
        // No concurrent access is allowed during destruction.
        while (try_pop()) {
        }
    }

    template <typename... Args>
    bool try_emplace(Args&&... args) noexcept {
        static_assert(
            std::is_nothrow_constructible_v<T, Args&&...>,
            "T construction must be noexcept");

        Cell* cell;
        std::size_t pos =
            enqueue_pos_.load(std::memory_order_relaxed);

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
                return false;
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

    bool try_push(const T& value) noexcept {
        static_assert(std::is_nothrow_copy_constructible_v<T>);
        return try_emplace(value);
    }

    bool try_push(T&& value) noexcept {
        static_assert(std::is_nothrow_move_constructible_v<T>);
        return try_emplace(std::move(value));
    }

    std::optional<T> try_pop() noexcept {
        static_assert(std::is_nothrow_move_constructible_v<T>);
        static_assert(std::is_nothrow_destructible_v<T>);

        Cell* cell;
        std::size_t pos =
            dequeue_pos_.load(std::memory_order_relaxed);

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
                return std::nullopt;
            } else {
                pos = dequeue_pos_.load(
                    std::memory_order_relaxed);
            }
        }

        T* item = cell->data();

        std::optional<T> result(
            std::in_place, std::move(*item));

        std::destroy_at(item);

        cell->sequence.store(
            pos + Capacity, std::memory_order_release);

        return result;
    }
};
