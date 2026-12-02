#pragma once

#include <cstdint>
#include "core/effect.hpp"
#include "core/triple_buffer.hpp"

namespace effects {

// Starter Effect #1: Pure-black circular calibration ring + IMU gravity-reactive glowing orb
// + touch ripple. Useful for verifying X-offset centering, QMI8658 orientation, and FT3168 touch.
class DiagnosticRingEffect final : public core::Effect {
public:
    const char* name() const override { return "Gravity Orb"; }

    void init(const core::CircleGeometry& geom) override;
    void onActivate() override;
    void onAction(core::EffectAction action) override;

    void update(float dt, const board::ImuData& imu,
                const board::TouchSnapshot& touch) override;
    void beginFrame() override;
    void render(board::StripBuffer& strip) override;

private:
    struct Snapshot {
        float orbX = 233.0f;
        float orbY = 233.0f;
        float orbRadius = 38.0f;
        float rippleX = 233.0f;
        float rippleY = 233.0f;
        float rippleRadius = 0.0f;
        float rippleAlpha = 0.0f;
        uint8_t paletteIdx = 0;
    };

    core::CircleGeometry geom_{};
    core::TripleBuffer<Snapshot> snapshots_{};

    // Physics state (Core 1 only)
    float x_ = 233.0f;
    float y_ = 233.0f;
    float vx_ = 0.0f;
    float vy_ = 0.0f;
    float rippleX_ = 233.0f;
    float rippleY_ = 233.0f;
    float rippleR_ = 0.0f;
    float rippleAlpha_ = 0.0f;
    uint8_t paletteIdx_ = 0;
};

}  // namespace effects
