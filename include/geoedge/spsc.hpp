// Single-producer single-consumer ring buffer without locks.
//
// One thread calls try_push, one other thread calls try_pop. Each index is written by one thread only and read by the other
// with acquire/release ordering, so there is no mutex and no heap use after construction. The two indices live on separate
// cache lines so that the two threads do not fight over one line (false sharing).
#pragma once
#include <atomic>
#include <cstddef>
#include <memory>

namespace geoedge {

template <class T, std::size_t Capacity>
class SpscRing {
    static_assert(Capacity >= 2 && (Capacity & (Capacity - 1)) == 0, "capacity must be a power of two");

public:
    bool try_push(const T& v) {
        const std::size_t h = head_.load(std::memory_order_relaxed);
        if (h - tail_cache_ >= Capacity) {  // looks full: refresh our copy of the consumer's index
            tail_cache_ = tail_.load(std::memory_order_acquire);
            if (h - tail_cache_ >= Capacity) return false;
        }
        buf_[h & (Capacity - 1)] = v;
        head_.store(h + 1, std::memory_order_release);
        return true;
    }
    bool try_pop(T& out) {
        const std::size_t t = tail_.load(std::memory_order_relaxed);
        if (t == head_cache_) {
            head_cache_ = head_.load(std::memory_order_acquire);
            if (t == head_cache_) return false;
        }
        out = buf_[t & (Capacity - 1)];
        tail_.store(t + 1, std::memory_order_release);
        return true;
    }

private:
    alignas(64) std::atomic<std::size_t> head_{0};
    std::size_t tail_cache_ = 0;  // producer's last view of tail_
    alignas(64) std::atomic<std::size_t> tail_{0};
    std::size_t head_cache_ = 0;  // consumer's last view of head_
    alignas(64) T buf_[Capacity];
};

}  // namespace geoedge
