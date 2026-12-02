#pragma once

#include <cstdint>
#include "board/display.hpp"
#include "board/imu.hpp"
#include "board/touch.hpp"

namespace core {

struct CircleGeometry {
    uint16_t width = 466;
    uint16_t height = 466;
    uint16_t cx = 233;
    uint16_t cy = 233;
    uint16_t radius = 233;
};

enum class EffectAction : uint8_t {
    None = 0,
    CycleVariant,    // BOOT short press: cycle color palette / variant or trigger splash
    TriggerImpulse,  // Tap / impulse stimulus
};

// Minimal C++ Effect interface split cleanly across Core 1 (update) and Core 0 (render).
// Each concrete Effect owns a TripleBuffer<Snapshot> so Core 0 renders strictly from
// an immutable snapshot without locking.
class Effect {
public:
    virtual ~Effect() = default;

    virtual const char* name() const = 0;

    // Called once during startup before tasks begin.
    virtual void init(const CircleGeometry& geom) = 0;

    // Called on Core 1 when this effect becomes active/inactive via swipe navigation.
    virtual void onActivate() {}
    virtual void onDeactivate() {}

    // Called on Core 1 in response to discrete actions (e.g., BOOT short press).
    virtual void onAction(EffectAction action) { (void)action; }

    // Core 1: step physics/state and publish a new immutable snapshot into TripleBuffer.
    virtual void update(float dt, const board::ImuData& imu,
                        const board::TouchSnapshot& touch) = 0;

    // Core 0: called once at the start of each frame to acquire the latest snapshot.
    virtual void beginFrame() = 0;

    // Core 0: render one horizontal strip [yStart, yStart + height) into internal SRAM.
    // Backgrounds should be pure black (board::kColorBlack) to minimize AMOLED power draw.
    virtual void render(board::StripBuffer& strip) = 0;
};

}  // namespace core
