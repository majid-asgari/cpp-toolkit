
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>

template <typename T, std::size_t Capacity>
class LockFreeQueue2 {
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
    LockFreeQueue2() noexcept {
        for (std::size_t i = 0; i < Capacity; ++i) {
            buffer_[i].sequence.store(
                i, std::memory_order_relaxed);
        }
    }

    LockFreeQueue2(const LockFreeQueue2&) = delete;
    LockFreeQueue2& operator=(const LockFreeQueue2&) = delete;

    ~LockFreeQueue2() {
        // Queue must not be accessed by other threads during destruction.
        while (pop_impl(nullptr)) {
        }
    }

    bool push(const T& value) noexcept {
        static_assert(std::is_nothrow_copy_constructible_v<T>);
        return push_impl(value);
    }

    bool push(T&& value) noexcept {
        static_assert(std::is_nothrow_move_constructible_v<T>);
        return push_impl(std::move(value));
    }

    bool pop(T& result) noexcept {
        static_assert(std::is_nothrow_move_assignable_v<T>);
        return pop_impl(&result);
    }

    // Returns all items currently in the queue as a vector.
    static_assert(std::is_nothrow_default_constructible_v<T>,
                  "pop_all() requires default-constructible T; "
                  "use pop_all(OutputIt) otherwise");

    std::vector<T> pop_all() {
        std::vector<T> out;
        T item;
        while (pop(item)) {
            out.push_back(std::move(item));
        }
        return out;
    }

private:
    template <typename U>
    bool push_impl(U&& value) noexcept {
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
                return false; // Full
            } else {
                pos = enqueue_pos_.load(
                    std::memory_order_relaxed);
            }
        }

        std::construct_at(
            cell->data(), std::forward<U>(value));

        cell->sequence.store(
            pos + 1, std::memory_order_release);

        return true;
    }

    bool pop_impl(T* result) noexcept {
        static_assert(std::is_nothrow_move_constructible_v<T>);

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
                return false; // Empty
            } else {
                pos = dequeue_pos_.load(
                    std::memory_order_relaxed);
            }
        }

        T* item = cell->data();

        if (result != nullptr) {
            *result = std::move(*item);
        }

        std::destroy_at(item);

        cell->sequence.store(
            pos + Capacity, std::memory_order_release);

        return true;
    }
};
