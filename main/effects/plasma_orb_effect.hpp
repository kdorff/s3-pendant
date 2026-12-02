#pragma once

#include <array>
#include <cstdint>
#include "core/effect.hpp"
#include "core/triple_buffer.hpp"

namespace effects {

// Starter Effect #2: Orbiting bioluminescent constellation reacting to gyro spin and touch,
// enabling immediate testing of swipe-to-switch navigation on pure black AMOLED background.
class PlasmaOrbEffect final : public core::Effect {
public:
    const char* name() const override { return "Orbital Sparks"; }

    void init(const core::CircleGeometry& geom) override;
    void onAction(core::EffectAction action) override;

    void update(float dt, const board::ImuData& imu,
                const board::TouchSnapshot& touch) override;
    void beginFrame() override;
    void render(board::StripBuffer& strip) override;

private:
    static constexpr size_t kNumOrbs = 6;

    struct Orb {
        float x = 233.0f;
        float y = 233.0f;
        float radius = 22.0f;
        uint8_t r = 255;
        uint8_t g = 128;
        uint8_t b = 255;
    };

    struct Snapshot {
        std::array<Orb, kNumOrbs> orbs{};
    };

    core::CircleGeometry geom_{};
    core::TripleBuffer<Snapshot> snapshots_{};

    float phase_ = 0.0f;
    float spinBoost_ = 0.0f;
    uint8_t themeIdx_ = 0;
};

}  // namespace effects
