#include "effects/diagnostic_ring_effect.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace effects {

namespace {

struct Palette {
    uint8_t coreR, coreG, coreB;
    uint8_t haloR, haloG, haloB;
    uint8_t ringR, ringG, ringB;
};

constexpr Palette kPalettes[] = {
    // Deep ocean cyan
    {180, 250, 255, 16, 150, 255, 22, 64, 96},
    // Bioluminescent emerald
    {200, 255, 220, 20, 210, 120, 18, 72, 48},
    // Solar amber
    {255, 240, 180, 255, 110, 16, 88, 44, 12},
    // Ultraviolet magenta
    {245, 205, 255, 190, 40, 255, 68, 22, 92},
};

constexpr size_t kNumPalettes = sizeof(kPalettes) / sizeof(kPalettes[0]);

}  // namespace

void DiagnosticRingEffect::init(const core::CircleGeometry& geom) {
    geom_ = geom;
    x_ = static_cast<float>(geom.cx);
    y_ = static_cast<float>(geom.cy);
    vx_ = 0.0f;
    vy_ = 0.0f;
    rippleAlpha_ = 0.0f;

    Snapshot initial;
    initial.orbX = x_;
    initial.orbY = y_;
    initial.paletteIdx = paletteIdx_;
    snapshots_.reset(initial);
}

void DiagnosticRingEffect::onActivate() {
    rippleX_ = static_cast<float>(geom_.cx);
    rippleY_ = static_cast<float>(geom_.cy);
    rippleR_ = 16.0f;
    rippleAlpha_ = 0.9f;
}

void DiagnosticRingEffect::onAction(core::EffectAction action) {
    if (action == core::EffectAction::CycleVariant) {
        paletteIdx_ = static_cast<uint8_t>((paletteIdx_ + 1) % kNumPalettes);
        // Kick a playful splash impulse
        vy_ -= 320.0f;
        rippleX_ = x_;
        rippleY_ = y_;
        rippleR_ = 20.0f;
        rippleAlpha_ = 1.0f;
    } else if (action == core::EffectAction::TriggerImpulse) {
        vy_ -= 240.0f;
    }
}

void DiagnosticRingEffect::update(float dt, const board::ImuData& imu,
                                  const board::TouchSnapshot& touch) {
    dt = std::clamp(dt, 0.001f, 0.05f);

    // Gravity acceleration from QMI8658 (fallback to gentle downward pull if IMU absent)
    const float gx = imu.valid ? (imu.ax * 1400.0f) : 0.0f;
    const float gy = imu.valid ? (imu.ay * 1400.0f) : 650.0f;

    vx_ += gx * dt;
    vy_ += gy * dt;

    // Touch attraction / splash
    if (touch.pressed) {
        const float dx = static_cast<float>(touch.x) - x_;
        const float dy = static_cast<float>(touch.y) - y_;
        vx_ += dx * 10.0f * dt;
        vy_ += dy * 10.0f * dt;
    }
    if (touch.gesture == board::TouchGesture::Tap) {
        rippleX_ = static_cast<float>(touch.x);
        rippleY_ = static_cast<float>(touch.y);
        rippleR_ = 12.0f;
        rippleAlpha_ = 1.0f;
    }

    // Smooth viscous damping
    const float damping = std::exp(-2.2f * dt);
    vx_ *= damping;
    vy_ *= damping;

    x_ += vx_ * dt;
    y_ += vy_ * dt;

    // Circular cylindrical boundary containment: keep full halo cleanly inside the blue rim
    constexpr float kOrbRadius = 34.0f;
    constexpr float kHaloPad = 14.0f;
    const float maxDist = static_cast<float>(geom_.radius) - (kOrbRadius + kHaloPad) - 5.0f;
    const float dx = x_ - static_cast<float>(geom_.cx);
    const float dy = y_ - static_cast<float>(geom_.cy);
    const float distSq = dx * dx + dy * dy;
    if (distSq > maxDist * maxDist && distSq > 1e-4f) {
        const float dist = std::sqrt(distSq);
        const float nx = dx / dist;
        const float ny = dy / dist;
        x_ = static_cast<float>(geom_.cx) + nx * maxDist;
        y_ = static_cast<float>(geom_.cy) + ny * maxDist;

        const float vn = vx_ * nx + vy_ * ny;
        if (vn > 0.0f) {
            constexpr float kRestitution = 0.65f;
            vx_ -= (1.0f + kRestitution) * vn * nx;
            vy_ -= (1.0f + kRestitution) * vn * ny;
        }
    }

    if (rippleAlpha_ > 0.01f) {
        rippleR_ += 240.0f * dt;
        rippleAlpha_ = std::max(0.0f, rippleAlpha_ - 1.6f * dt);
    }

    Snapshot& out = snapshots_.back();
    out.orbX = x_;
    out.orbY = y_;
    out.orbRadius = kOrbRadius;
    out.rippleX = rippleX_;
    out.rippleY = rippleY_;
    out.rippleRadius = rippleR_;
    out.rippleAlpha = rippleAlpha_;
    out.paletteIdx = paletteIdx_;
    snapshots_.publish();
}

void DiagnosticRingEffect::beginFrame() {
    snapshots_.acquire();
}

void DiagnosticRingEffect::render(board::StripBuffer& strip) {
    // Pure black background (minimizes AMOLED power draw)
    std::memset(strip.pixels, 0,
                static_cast<size_t>(strip.width) * strip.height * sizeof(uint16_t));

    const Snapshot& s = snapshots_.front();
    const Palette& pal = kPalettes[s.paletteIdx % kNumPalettes];

    const int cx = static_cast<int>(geom_.cx);
    const int cy = static_cast<int>(geom_.cy);
    const int outerR = static_cast<int>(geom_.radius) - 1;
    const int innerRingR = outerR - 3;
    const int outerR2 = outerR * outerR;
    const int innerRingR2 = innerRingR * innerRingR;
    const uint16_t ringColor = board::rgb565Be(pal.ringR, pal.ringG, pal.ringB);

    const int orbCx = static_cast<int>(s.orbX);
    const int orbCy = static_cast<int>(s.orbY);
    const int haloR = static_cast<int>(s.orbRadius) + 14;
    const int coreR2 = static_cast<int>(s.orbRadius * s.orbRadius);
    const int haloR2 = haloR * haloR;

    const bool hasRipple = s.rippleAlpha > 0.04f;
    const int ripCx = static_cast<int>(s.rippleX);
    const int ripCy = static_cast<int>(s.rippleY);
    const int ripMinR = std::max(0, static_cast<int>(s.rippleRadius) - 3);
    const int ripMaxR = static_cast<int>(s.rippleRadius) + 3;
    const int ripMinR2 = ripMinR * ripMinR;
    const int ripMaxR2 = ripMaxR * ripMaxR;
    const uint16_t ripColor = board::rgb565Be(
        static_cast<uint8_t>(pal.haloR * s.rippleAlpha),
        static_cast<uint8_t>(pal.haloG * s.rippleAlpha),
        static_cast<uint8_t>(pal.haloB * s.rippleAlpha));

    for (uint16_t row = 0; row < strip.height; ++row) {
        const int y = static_cast<int>(strip.yStart + row);
        const int dyC = y - cy;
        const int dyC2 = dyC * dyC;
        if (dyC2 > outerR2) {
            continue;
        }

        uint16_t* line = strip.pixels + static_cast<size_t>(row) * strip.width;

        // 1. Subtle 3px circular perimeter rim (great for verifying +6px X-offset centering)
        const int spanOuter = static_cast<int>(std::sqrt(static_cast<float>(outerR2 - dyC2)));
        const int xLeft = std::max(0, cx - spanOuter);
        const int xRight = std::min<int>(strip.width - 1, cx + spanOuter);

        if (dyC2 >= innerRingR2) {
            for (int x = xLeft; x <= xRight; ++x) {
                line[x] = ringColor;
            }
        } else {
            const int spanInner =
                static_cast<int>(std::sqrt(static_cast<float>(innerRingR2 - dyC2)));
            const int xInnerL = std::max(xLeft, cx - spanInner);
            const int xInnerR = std::min(xRight, cx + spanInner);
            for (int x = xLeft; x < xInnerL; ++x) {
                line[x] = ringColor;
            }
            for (int x = xInnerR + 1; x <= xRight; ++x) {
                line[x] = ringColor;
            }
        }

        // 2. Touch / action expanding ripple ring
        if (hasRipple) {
            const int dyR = y - ripCy;
            const int dyR2 = dyR * dyR;
            if (dyR2 <= ripMaxR2) {
                const int rxSpan =
                    static_cast<int>(std::sqrt(static_cast<float>(ripMaxR2 - dyR2)));
                const int rx0 = std::max(xLeft, ripCx - rxSpan);
                const int rx1 = std::min(xRight, ripCx + rxSpan);
                for (int x = rx0; x <= rx1; ++x) {
                    const int dxR = x - ripCx;
                    const int d2 = dxR * dxR + dyR2;
                    if (d2 >= ripMinR2 && d2 <= ripMaxR2) {
                        line[x] = ripColor;
                    }
                }
            }
        }

        // 3. Glowing gravity orb (radial falloff inside bounding span only -> fast!)
        const int dyO = y - orbCy;
        const int dyO2 = dyO * dyO;
        if (dyO2 < haloR2) {
            const int spanO = static_cast<int>(std::sqrt(static_cast<float>(haloR2 - dyO2)));
            const int ox0 = std::max(xLeft, orbCx - spanO);
            const int ox1 = std::min(xRight, orbCx + spanO);
            for (int x = ox0; x <= ox1; ++x) {
                const int dxO = x - orbCx;
                const int d2 = dxO * dxO + dyO2;
                if (d2 >= haloR2) {
                    continue;
                }
                if (d2 <= coreR2) {
                    // Bright glossy core
                    const float t = 1.0f - (static_cast<float>(d2) / static_cast<float>(coreR2));
                    const uint8_t r = static_cast<uint8_t>(
                        pal.haloR + (pal.coreR - pal.haloR) * t);
                    const uint8_t g = static_cast<uint8_t>(
                        pal.haloG + (pal.coreG - pal.haloG) * t);
                    const uint8_t b = static_cast<uint8_t>(
                        pal.haloB + (pal.coreB - pal.haloB) * t);
                    line[x] = board::rgb565Be(r, g, b);
                } else {
                    // Soft outer glow fading to pure black
                    const float t = 1.0f -
                        static_cast<float>(d2 - coreR2) / static_cast<float>(haloR2 - coreR2);
                    const float falloff = t * t;
                    line[x] = board::rgb565Be(
                        static_cast<uint8_t>(pal.haloR * falloff),
                        static_cast<uint8_t>(pal.haloG * falloff),
                        static_cast<uint8_t>(pal.haloB * falloff));
                }
            }
        }
    }
}

}  // namespace effects
