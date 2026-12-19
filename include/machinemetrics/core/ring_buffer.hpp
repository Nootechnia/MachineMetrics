#pragma once

#include <atomic>
#include <cstddef>
#include <new>
#include <optional>
#include <type_traits>
#include <vector>

namespace mm {

/// Pre-allocated, cache-line aligned, lock-free Single-Producer Single-Consumer ring buffer.
/// Designed to avoid heap allocations and mutex contention inside the telemetry hot path.
template <typename T>
class SpscRingBuffer {
    static_assert(std::is_move_constructible_v<T> || std::is_copy_constructible_v<T>,
                  "SpscRingBuffer element type must be movable or copyable");

public:
    explicit SpscRingBuffer(std::size_t capacity_power_of_two)
        : capacity_(next_power_of_two(capacity_power_of_two < 2 ? 2 : capacity_power_of_two)),
          mask_(capacity_ - 1),
          storage_(capacity_) {}

    /// Non-blocking push from producer thread. Returns false when full.
    bool try_push(const T& item) {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        const std::size_t next = (head + 1) & mask_;
        if (next == tail_.load(std::memory_order_acquire)) {
            dropped_.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        storage_[head] = item;
        head_.store(next, std::memory_order_release);
        return true;
    }

    /// Non-blocking move push from producer thread. Returns false when full.
    bool try_push(T&& item) {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        const std::size_t next = (head + 1) & mask_;
        if (next == tail_.load(std::memory_order_acquire)) {
            dropped_.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        storage_[head] = std::move(item);
        head_.store(next, std::memory_order_release);
        return true;
    }

    /// Non-blocking pop from consumer thread.
    std::optional<T> try_pop() {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        if (tail == head_.load(std::memory_order_acquire)) {
            return std::nullopt;
        }
        T item = std::move(storage_[tail]);
        tail_.store((tail + 1) & mask_, std::memory_order_release);
        return item;
    }

    /// Drains all currently queued items into an output vector.
    std::size_t drain_into(std::vector<T>& out) {
        std::size_t count = 0;
        while (auto item = try_pop()) {
            out.push_back(std::move(*item));
            ++count;
        }
        return count;
    }

    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_ - 1; }
    [[nodiscard]] std::size_t dropped_count() const noexcept {
        return dropped_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] bool empty() const noexcept {
        return head_.load(std::memory_order_acquire) == tail_.load(std::memory_order_acquire);
    }
    [[nodiscard]] bool full() const noexcept {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        return ((head + 1) & mask_) == tail_.load(std::memory_order_acquire);
    }

private:
    static std::size_t next_power_of_two(std::size_t v) noexcept {
        std::size_t p = 1;
        while (p < v) {
            p <<= 1;
        }
        return p;
    }

    const std::size_t capacity_;
    const std::size_t mask_;
    std::vector<T> storage_;

    alignas(64) std::atomic<std::size_t> head_{0};
    alignas(64) std::atomic<std::size_t> tail_{0};
    alignas(64) std::atomic<std::size_t> dropped_{0};
};

}  // namespace mm
