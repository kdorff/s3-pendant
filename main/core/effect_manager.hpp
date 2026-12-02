#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include "board/display.hpp"
#include "board/imu.hpp"
#include "board/touch.hpp"
#include "core/effect.hpp"

namespace core {

// Coordinates registered effects, lock-free swipe switching, and Core 0 / Core 1 dispatch.
class EffectManager {
public:
    static constexpr size_t kMaxEffects = 12;

    EffectManager() = default;

    bool registerEffect(Effect* effect);
    void initAll(const CircleGeometry& geom);

    // Safe to call from Core 0 (swipe gesture or BOOT short press)
    void requestNextEffect();
    void requestPrevEffect();
    void requestAction(EffectAction action);

    // Core 1: process pending switches/actions and step the active effect
    void updateActive(float dt, const board::ImuData& imu,
                      const board::TouchSnapshot& touch);

    // Core 0: latch active effect & snapshot, then stream horizontal DMA strips
    void renderFrame(board::Display& display, bool touchLocked);

    size_t count() const { return count_; }
    size_t activeIndex() const { return activeIdx_.load(std::memory_order_acquire); }
    const char* activeName() const;

private:
    std::array<Effect*, kMaxEffects> effects_{};
    size_t count_ = 0;
    CircleGeometry geom_{};

    std::atomic<size_t> activeIdx_{0};
    std::atomic<int8_t> pendingSwitchDelta_{0};
    std::atomic<uint8_t> pendingAction_{static_cast<uint8_t>(EffectAction::None)};
};

}  // namespace core
