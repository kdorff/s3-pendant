#include "effects/plasma_orb_effect.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace effects {

namespace {

constexpr float kTwoPi = 6.2831853f;

struct ThemeColor {
    uint8_t r, g, b;
};

constexpr ThemeColor kThemes[3][6] = {
    // Aurora
    {{40, 230, 255}, {80, 255, 170}, {160, 120, 255},
     {30, 180, 255}, {120, 255, 220}, {210, 110, 255}},
    // Ember
    {{255, 90, 20}, {255, 180, 30}, {255, 50, 80},
     {255, 135, 15}, {255, 225, 90}, {230, 40, 40}},
    // Prism
    {{255, 60, 130}, {255, 190, 40}, {60, 240, 130},
     {40, 190, 255}, {140, 90, 255}, {255, 100, 230}},
};

}  // namespace

void PlasmaOrbEffect::init(const core::CircleGeometry& geom) {
    geom_ = geom;
    phase_ = 0.0f;
    spinBoost_ = 0.0f;
    Snapshot initSnap;
    snapshots_.reset(initSnap);
}

void PlasmaOrbEffect::onAction(core::EffectAction action) {
    if (action == core::EffectAction::CycleVariant) {
        themeIdx_ = static_cast<uint8_t>((themeIdx_ + 1) % 3);
        spinBoost_ += 3.5f;
    }
}

void PlasmaOrbEffect::update(float dt, const board::ImuData& imu,
                             const board::TouchSnapshot& touch) {
    dt = std::clamp(dt, 0.001f, 0.05f);

    const float gyroKick = imu.valid ? (imu.gz * 0.015f) : 0.0f;
    spinBoost_ *= std::exp(-2.5f * dt);
    phase_ += (1.15f + spinBoost_ + gyroKick) * dt;
    if (phase_ > kTwoPi * 100.0f) {
        phase_ -= kTwoPi * 100.0f;
    }

    const float anchorX = touch.pressed ? static_cast<float>(touch.x)
                                        : static_cast<float>(geom_.cx);
    const float anchorY = touch.pressed ? static_cast<float>(touch.y)
                                        : static_cast<float>(geom_.cy);

    Snapshot& out = snapshots_.back();
    for (size_t i = 0; i < kNumOrbs; ++i) {
        const float idxF = static_cast<float>(i);
        const float angle = phase_ * (1.0f + 0.14f * idxF) + idxF * (kTwoPi / kNumOrbs);
        const float orbitR = 72.0f + 82.0f * std::sin(phase_ * 0.7f + idxF * 1.1f);
        float ox = anchorX + std::cos(angle) * orbitR;
        float oy = anchorY + std::sin(angle) * orbitR;

        // Clamp inside circular viewport
        const float dx = ox - static_cast<float>(geom_.cx);
        const float dy = oy - static_cast<float>(geom_.cy);
        const float maxR = static_cast<float>(geom_.radius) - 34.0f;
        const float d2 = dx * dx + dy * dy;
        if (d2 > maxR * maxR && d2 > 1e-4f) {
            const float invD = maxR / std::sqrt(d2);
            ox = static_cast<float>(geom_.cx) + dx * invD;
            oy = static_cast<float>(geom_.cy) + dy * invD;
        }

        const ThemeColor& c = kThemes[themeIdx_][i];
        out.orbs[i] = Orb{ox, oy, 26.0f + 4.0f * std::sin(phase_ * 2.0f + idxF), c.r, c.g, c.b};
    }
    snapshots_.publish();
}

void PlasmaOrbEffect::beginFrame() {
    snapshots_.acquire();
}

void PlasmaOrbEffect::render(board::StripBuffer& strip) {
    std::memset(strip.pixels, 0,
                static_cast<size_t>(strip.width) * strip.height * sizeof(uint16_t));

    const Snapshot& s = snapshots_.front();
    const int cx = static_cast<int>(geom_.cx);
    const int cy = static_cast<int>(geom_.cy);
    const int maxR2 = static_cast<int>(geom_.radius - 1) * static_cast<int>(geom_.radius - 1);

    for (uint16_t row = 0; row < strip.height; ++row) {
        const int y = static_cast<int>(strip.yStart + row);
        const int dyC = y - cy;
        const int dyC2 = dyC * dyC;
        if (dyC2 > maxR2) {
            continue;
        }
        const int spanC = static_cast<int>(std::sqrt(static_cast<float>(maxR2 - dyC2)));
        const int xLeft = std::max(0, cx - spanC);
        const int xRight = std::min<int>(strip.width - 1, cx + spanC);
        uint16_t* line = strip.pixels + static_cast<size_t>(row) * strip.width;

        for (const Orb& orb : s.orbs) {
            const int rInt = static_cast<int>(orb.radius);
            const int dy = y - static_cast<int>(orb.y);
            const int dy2 = dy * dy;
            const int r2 = rInt * rInt;
            if (dy2 >= r2) {
                continue;
            }
            const int span = static_cast<int>(std::sqrt(static_cast<float>(r2 - dy2)));
            const int x0 = std::max(xLeft, static_cast<int>(orb.x) - span);
            const int x1 = std::min(xRight, static_cast<int>(orb.x) + span);
            const float invR2 = 1.0f / static_cast<float>(r2);

            for (int x = x0; x <= x1; ++x) {
                const int dx = x - static_cast<int>(orb.x);
                const int d2 = dx * dx + dy2;
                if (d2 >= r2) {
                    continue;
                }
                const float falloff = 1.0f - static_cast<float>(d2) * invR2;
                const float intensity = falloff * falloff;
                line[x] = board::rgb565Be(
                    static_cast<uint8_t>(orb.r * intensity),
                    static_cast<uint8_t>(orb.g * intensity),
                    static_cast<uint8_t>(orb.b * intensity));
            }
        }
    }
}

}  // namespace effects
