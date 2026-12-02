#pragma once

#include <atomic>
#include <cstdint>

namespace core {

// Wait-free, lock-free single-producer / single-consumer triple buffer.
// Producer (e.g. Core 1 physics) writes to back() and calls publish().
// Consumer (e.g. Core 0 render) calls acquire() once per frame and reads immutable front().
template <typename T>
class TripleBuffer {
public:
    TripleBuffer() = default;

    explicit TripleBuffer(const T& initial) {
        reset(initial);
    }

    // Initialize all three slots before starting concurrent tasks.
    void reset(const T& initial) {
        buffers_[0] = initial;
        buffers_[1] = initial;
        buffers_[2] = initial;
        writeIdx_ = 0;
        readIdx_ = 1;
        sharedState_.store(2U, std::memory_order_relaxed);
    }

    // Producer-only: mutable reference to the private write slot.
    T& back() noexcept {
        return buffers_[writeIdx_];
    }

    // Producer-only: atomically publish back() as the latest ready snapshot.
    void publish() noexcept {
        const uint8_t nextShared = static_cast<uint8_t>(writeIdx_ | kDirtyBit);
        const uint8_t prev = sharedState_.exchange(nextShared, std::memory_order_acq_rel);
        writeIdx_ = static_cast<uint8_t>(prev & kIndexMask);
    }

    // Consumer-only: latch the newest published snapshot if one is available.
    bool acquire() noexcept {
        const uint8_t current = sharedState_.load(std::memory_order_relaxed);
        if ((current & kDirtyBit) == 0) {
            return false;
        }
        const uint8_t prev = sharedState_.exchange(readIdx_, std::memory_order_acq_rel);
        readIdx_ = static_cast<uint8_t>(prev & kIndexMask);
        return true;
    }

    // Consumer-only: immutable reference to the latched front snapshot.
    const T& front() const noexcept {
        return buffers_[readIdx_];
    }

private:
    static constexpr uint8_t kIndexMask = 0x03U;
    static constexpr uint8_t kDirtyBit = 0x04U;

    T buffers_[3]{};
    uint8_t writeIdx_ = 0;
    uint8_t readIdx_ = 1;
    std::atomic<uint8_t> sharedState_{2U};
};

}  // namespace core
