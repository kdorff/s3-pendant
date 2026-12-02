#include "effects/fluid_effect.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace effects {

namespace {

constexpr float kPi = 3.14159265f;
constexpr float kDegToRad = kPi / 180.0f;

// Thin watch-crystal cylindrical chamber (XY radius = 0.96, thin Z slice forces tall XY pooling!)
constexpr float kWallRadius = 0.96f;
constexpr float kZHalf = 0.055f;
constexpr float kWorldToHalfPx = 112.0f;  // 224 full-res px (leaves ~9 px rim margin)
constexpr float kWorldToFullPx = 224.0f;

// Multi-iteration Double-Density Relaxation + XSPH — tall incompressible pool, calm at rest
constexpr float kH = 0.175f;
constexpr float kH2 = kH * kH;
constexpr float kInvH = 1.0f / kH;
constexpr float kRestDensity = 1.6f;
constexpr float kStiffness = 38.0f;
constexpr float kNearStiffness = 62.0f;
constexpr float kSigma = 0.40f;       // Linear viscosity
constexpr float kBeta = 0.35f;        // Quadratic shock absorption on hard shakes
constexpr float kGravityScale = 14.5f;
constexpr float kMaxSpeed = 5.2f;
constexpr float kMaxIterDisp = 0.012f;  // Per-iteration displacement cap (3 iters = incompressible!)
constexpr int kRelaxIters = 3;

// Spatial grid: 12x12 covering [-1.08, +1.08] -> cell size = 0.18 >= kH (0.175)
constexpr float kGridMin = -1.08f;
constexpr float kCellSize = 0.18f;
constexpr float kInvCellSize = 1.0f / kCellSize;

// Anti-aliased metaball iso-surface thresholds (kernel peak = 255)
constexpr uint16_t kEdgeThreshold = 108;
constexpr uint16_t kSurfaceThreshold = 140;

// Light vector in native half-res coordinates pointing from wearer's upper-left
#if defined(CONFIG_BOARD_ORIENT_USB_UP)
constexpr int kLightDx = -5;
constexpr int kLightDy = +6;
#elif defined(CONFIG_BOARD_ORIENT_USB_DOWN)
constexpr int kLightDx = +5;
constexpr int kLightDy = -6;
#elif defined(CONFIG_BOARD_ORIENT_USB_RIGHT)
constexpr int kLightDx = +6;
constexpr int kLightDy = +5;
#else  // CONFIG_BOARD_ORIENT_USB_LEFT
constexpr int kLightDx = -6;
constexpr int kLightDy = -5;
#endif

struct FluidPalette {
    uint8_t deepR, deepG, deepB;
    uint8_t midR, midG, midB;
    uint8_t foamR, foamG, foamB;
    uint8_t rimR, rimG, rimB;
};

constexpr FluidPalette kPalettes[] = {
    // 0: Deep Ocean Water
    {0, 42, 122,   18, 184, 255,   218, 250, 255,   14, 46, 76},
    // 1: Bioluminescent Reef
    {0, 64, 60,    22, 236, 162,   220, 255, 238,   14, 60, 48},
    // 2: Molten Amber / Honey
    {116, 26, 0,   255, 138, 18,   255, 240, 178,   76, 36, 10},
    // 3: Electric Plasma Violet
    {60, 10, 122,  192, 58, 255,   248, 214, 255,   54, 20, 82},
    // 4: Liquid Mercury
    {40, 48, 62,   152, 178, 204,  248, 252, 255,   38, 46, 58},
};

constexpr size_t kNumPalettes = sizeof(kPalettes) / sizeof(kPalettes[0]);

inline uint8_t clampU8(int v) noexcept {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return static_cast<uint8_t>(v);
}

inline int gridCoord(float v) noexcept {
    int c = static_cast<int>((v - kGridMin) * kInvCellSize);
    if (c < 0) return 0;
    if (c >= 12) return 11;
    return c;
}

// Fast C++20 strict-aliasing-safe inverse square root (~8 cycles on ESP32-S3 FPU)
inline float fastInvSqrt(float x) noexcept {
    const float halfX = 0.5f * x;
    uint32_t bits = std::bit_cast<uint32_t>(x);
    bits = 0x5F3759DFU - (bits >> 1);
    float y = std::bit_cast<float>(bits);
    y = y * (1.5f - halfX * y * y);
    return y;
}

}  // namespace

void FluidEffect::init(const core::CircleGeometry& geom) {
    geom_ = geom;
    buildRenderLuts();
    rebuildPaletteLut(paletteIdx_);
    seedParticles();
    publishSnapshot();
    snapshots_.acquire();
    const Snapshot seeded = snapshots_.front();
    snapshots_.reset(seeded);
}

void FluidEffect::buildRenderLuts() {
    // 1. Precompute half-res quartic metaball kernel + exact per-row non-zero spans
    const float invR2 = 1.0f / static_cast<float>(kSplatRadius * kSplatRadius);
    for (int dy = -kSplatRadius; dy <= kSplatRadius; ++dy) {
        const int ky = dy + kSplatRadius;
        int8_t minDx = kSplatRadius + 1;
        int8_t maxDx = -(kSplatRadius + 1);
        for (int dx = -kSplatRadius; dx <= kSplatRadius; ++dx) {
            const float r2 = static_cast<float>(dx * dx + dy * dy) * invR2;
            uint8_t val = 0;
            if (r2 < 1.0f) {
                const float t = 1.0f - r2;
                val = static_cast<uint8_t>(255.0f * t * t + 0.5f);
                if (val > 0) {
                    if (dx < minDx) minDx = static_cast<int8_t>(dx);
                    if (dx > maxDx) maxDx = static_cast<int8_t>(dx);
                }
            }
            splatKernel_[static_cast<size_t>(ky * kSplatSize + (dx + kSplatRadius))] = val;
        }
        kernelSpanMin_[ky] = minDx;
        kernelSpanMax_[ky] = maxDx;
    }

    // 2. Precompute half-res circular bounds (inset by 1 px for safe 3x3 gradient reads)
    const int hCx = kFieldW / 2;
    const int hCy = kFieldHMax / 2;
    const int hOuterR = (kFieldW / 2) - 1;
    const int hOuterR2 = hOuterR * hOuterR;
    for (int hy = 0; hy < kFieldHMax; ++hy) {
        const int dy = hy - hCy;
        const int dy2 = dy * dy;
        if (dy2 > hOuterR2) {
            halfXMin_[hy] = 1;
            halfXMax_[hy] = 0;
        } else {
            const int span = static_cast<int>(std::sqrt(static_cast<float>(hOuterR2 - dy2)));
            halfXMin_[hy] = static_cast<int16_t>(std::max(1, hCx - span));
            halfXMax_[hy] = static_cast<int16_t>(std::min(kFieldW - 2, hCx + span));
        }
    }

    // 3. Precompute full-res 466x466 circular crystal rim bounds
    const int cx = static_cast<int>(geom_.cx);
    const int cy = static_cast<int>(geom_.cy);
    const int outerR = static_cast<int>(geom_.radius) - 1;
    const int innerR = outerR - 2;
    const int outerR2 = outerR * outerR;
    const int innerR2 = innerR * innerR;

    for (uint16_t y = 0; y < board::kDisplayHeight; ++y) {
        const int dy = static_cast<int>(y) - cy;
        const int dy2 = dy * dy;
        if (dy2 > outerR2) {
            fullXMin_[y] = 1;
            fullXMax_[y] = 0;
            rimInnerMin_[y] = 1;
            rimInnerMax_[y] = 0;
        } else {
            const int span = static_cast<int>(std::sqrt(static_cast<float>(outerR2 - dy2)));
            fullXMin_[y] = static_cast<int16_t>(std::max(0, cx - span));
            fullXMax_[y] = static_cast<int16_t>(
                std::min<int>(board::kDisplayWidth - 1, cx + span));
            if (dy2 >= innerR2) {
                rimInnerMin_[y] = 1;
                rimInnerMax_[y] = 0;
            } else {
                const int inSpan =
                    static_cast<int>(std::sqrt(static_cast<float>(innerR2 - dy2)));
                rimInnerMin_[y] = static_cast<int16_t>(std::max(0, cx - inSpan));
                rimInnerMax_[y] = static_cast<int16_t>(
                    std::min<int>(board::kDisplayWidth - 1, cx + inSpan));
            }
        }
    }
}

void FluidEffect::rebuildPaletteLut(uint8_t paletteIdx) {
    const FluidPalette& pal = kPalettes[paletteIdx % kNumPalettes];
    cachedPaletteIdx_ = paletteIdx;
    rimColorBe_ = board::rgb565Be(pal.rimR, pal.rimG, pal.rimB);

    for (int e = 0; e < 16; ++e) {
        const float alpha = static_cast<float>(e + 1) / 16.0f;
        const float glow = alpha * alpha;
        edgeLut_[e] = board::rgb565Be(
            clampU8(static_cast<int>(pal.midR * glow)),
            clampU8(static_cast<int>(pal.midG * glow)),
            clampU8(static_cast<int>(pal.midB * glow)));
    }

    for (int f = 0; f < 16; ++f) {
        const float foamT = static_cast<float>(f) / 15.0f;
        for (int s = 0; s < 32; ++s) {
            float r, g, b;
            if (s < 16) {
                const float t = static_cast<float>(s) / 15.0f;
                r = pal.deepR + (pal.midR - pal.deepR) * t;
                g = pal.deepG + (pal.midG - pal.deepG) * t;
                b = pal.deepB + (pal.midB - pal.deepB) * t;
                if (s < 6) {
                    const float dark = 0.55f + 0.45f * (static_cast<float>(s) / 6.0f);
                    r *= dark;
                    g *= dark;
                    b *= (0.70f + 0.30f * (static_cast<float>(s) / 6.0f));
                }
            } else {
                const float spec = static_cast<float>(s - 16) / 15.0f;
                const float spec2 = spec * spec;
                r = pal.midR + (255.0f - pal.midR) * (0.25f * spec + 0.75f * spec2);
                g = pal.midG + (255.0f - pal.midG) * (0.25f * spec + 0.75f * spec2);
                b = pal.midB + (255.0f - pal.midB) * (0.25f * spec + 0.75f * spec2);
            }

            r += (pal.foamR - r) * (foamT * 0.72f);
            g += (pal.foamG - g) * (foamT * 0.72f);
            b += (pal.foamB - b) * (foamT * 0.72f);

            shadeLut_[static_cast<size_t>((f << 5) | s)] = board::rgb565Be(
                clampU8(static_cast<int>(r)),
                clampU8(static_cast<int>(g)),
                clampU8(static_cast<int>(b)));
        }
    }
}

void FluidEffect::seedParticles() {
    constexpr float kGoldenAngle = 2.39996323f;
    for (uint16_t i = 0; i < kParticleCount; ++i) {
        const float frac = (static_cast<float>(i) + 0.5f) / static_cast<float>(kParticleCount);
        const float r = 0.78f * std::sqrt(frac);
        const float theta = static_cast<float>(i) * kGoldenAngle;
        x_[i] = r * std::cos(theta);
        y_[i] = r * std::sin(theta);
        z_[i] = (((i % 5) - 2) * (kZHalf * 0.35f));
        prevX_[i] = x_[i];
        prevY_[i] = y_[i];
        prevZ_[i] = z_[i];
        vx_[i] = 0.0f;
        vy_[i] = 0.0f;
        vz_[i] = 0.0f;
    }
    imuFilterInit_ = false;
    filtAx_ = 0.0f;
    filtAy_ = 1.0f;
    filtAz_ = 0.0f;
    prevGzRad_ = 0.0f;
    filteredAlphaZ_ = 0.0f;
    hadTouch_ = false;
}

void FluidEffect::onActivate() {
    for (uint16_t i = 0; i < kParticleCount; ++i) {
        vx_[i] += -y_[i] * 1.5f;
        vy_[i] += x_[i] * 1.5f;
    }
}

void FluidEffect::onAction(core::EffectAction action) {
    if (action == core::EffectAction::CycleVariant) {
        paletteIdx_ = static_cast<uint8_t>((paletteIdx_ + 1) % kNumPalettes);
        for (uint16_t i = 0; i < kParticleCount; ++i) {
            const float angle = static_cast<float>(i) * 0.71f;
            vx_[i] += std::cos(angle) * 2.2f - y_[i] * 2.6f;
            vy_[i] += std::sin(angle) * 2.2f + x_[i] * 2.6f;
            vz_[i] += ((i & 1) ? 0.7f : -0.7f);
        }
    } else if (action == core::EffectAction::TriggerImpulse) {
        for (uint16_t i = 0; i < kParticleCount; ++i) {
            vx_[i] += -y_[i] * 3.0f;
            vy_[i] += x_[i] * 3.0f;
        }
    }
}

void FluidEffect::buildSpatialGrid() {
    cellHead_.fill(-1);
    for (uint16_t i = 0; i < kParticleCount; ++i) {
        const int cell = gridCoord(y_[i]) * kGridRes + gridCoord(x_[i]);
        nextInCell_[i] = cellHead_[cell];
        cellHead_[cell] = static_cast<int16_t>(i);
    }
}

void FluidEffect::stepPhysics(float dt, const board::ImuData& imu,
                              const board::TouchSnapshot& touch) {
    // 1. Apply smoothed external forces (gravity + walk accel + deadbanded gyro swirl)
    if (imu.valid) {
        const float rawGzDeg = (std::fabs(imu.gz) < 3.5f) ? 0.0f : imu.gz;
        const float gzRad = rawGzDeg * kDegToRad;

        if (!imuFilterInit_) {
            filtAx_ = imu.ax;
            filtAy_ = imu.ay;
            filtAz_ = imu.az;
            prevGzRad_ = gzRad;
            filteredAlphaZ_ = 0.0f;
            imuFilterInit_ = true;
        } else {
            // Fast low-pass (~10 Hz @ 125 Hz) strips MEMS jitter while preserving tilts & shakes
            constexpr float kAccelAlpha = 0.35f;
            filtAx_ += (imu.ax - filtAx_) * kAccelAlpha;
            filtAy_ += (imu.ay - filtAy_) * kAccelAlpha;
            filtAz_ += (imu.az - filtAz_) * kAccelAlpha;

            const float rawAlpha = std::clamp((gzRad - prevGzRad_) / dt, -25.0f, 25.0f);
            prevGzRad_ = gzRad;
            filteredAlphaZ_ = filteredAlphaZ_ * 0.82f + rawAlpha * 0.18f;
        }

        const float gx = std::clamp(filtAx_, -3.2f, 3.2f) * kGravityScale;
        const float gy = std::clamp(filtAy_, -3.2f, 3.2f) * kGravityScale;
        const float gz = std::clamp(filtAz_, -3.2f, 3.2f) * (kGravityScale * 0.30f);

        const float swirl = filteredAlphaZ_ * 0.30f;
        const float centrif = std::min(gzRad * gzRad, 16.0f) * 0.12f;

        for (uint16_t i = 0; i < kParticleCount; ++i) {
            vx_[i] += (gx - swirl * y_[i] + centrif * x_[i]) * dt;
            vy_[i] += (gy + swirl * x_[i] + centrif * y_[i]) * dt;
            vz_[i] += gz * dt;
        }
    } else {
        const float gyDt = kGravityScale * dt;
        for (uint16_t i = 0; i < kParticleCount; ++i) {
            vy_[i] += gyDt;
        }
    }

    // 2. Finger stir / displacement on touch
    if (touch.pressed) {
        const float tx = (static_cast<float>(touch.x) - static_cast<float>(geom_.cx)) / kWorldToFullPx;
        const float ty = (static_cast<float>(touch.y) - static_cast<float>(geom_.cy)) / kWorldToFullPx;
        float tvx = 0.0f;
        float tvy = 0.0f;
        if (hadTouch_) {
            tvx = std::clamp((tx - lastTouchWx_) / dt, -6.5f, 6.5f);
            tvy = std::clamp((ty - lastTouchWy_) / dt, -6.5f, 6.5f);
        }
        hadTouch_ = true;
        lastTouchWx_ = tx;
        lastTouchWy_ = ty;

        constexpr float kTouchR = 0.30f;
        constexpr float kTouchR2 = kTouchR * kTouchR;
        for (uint16_t i = 0; i < kParticleCount; ++i) {
            const float dx = x_[i] - tx;
            const float dy = y_[i] - ty;
            const float d2 = dx * dx + dy * dy;
            if (d2 < kTouchR2 && d2 > 1e-5f) {
                const float invD = fastInvSqrt(d2);
                const float d = d2 * invD;
                const float w = 1.0f - (d / kTouchR);
                const float push = 14.0f * w * dt * invD;
                vx_[i] += dx * push + (tvx - vx_[i]) * (8.0f * w * dt);
                vy_[i] += dy * push + (tvy - vy_[i]) * (8.0f * w * dt);
            }
        }
    } else {
        hadTouch_ = false;
    }

    // Save previous positions and predict forward
    for (uint16_t i = 0; i < kParticleCount; ++i) {
        prevX_[i] = x_[i];
        prevY_[i] = y_[i];
        prevZ_[i] = z_[i];
        x_[i] += vx_[i] * dt;
        y_[i] += vy_[i] * dt;
        z_[i] += vz_[i] * dt;
    }

    // 3. Single spatial-grid build + single symmetric (j > i) pair pass:
    //    applies viscosity impulses, accumulates rho & rhoNear, and records active pairs!
    buildSpatialGrid();
    rho_.fill(0.0f);
    rhoNear_.fill(0.0f);

    size_t pairCount = 0;
    const float halfDt = 0.5f * dt;
    const float dt2 = dt * dt;

    for (uint16_t i = 0; i < kParticleCount; ++i) {
        const float xi = x_[i];
        const float yi = y_[i];
        const float zi = z_[i];
        const float vxi = vx_[i];
        const float vyi = vy_[i];
        const float vzi = vz_[i];

        const int cx = gridCoord(xi);
        const int cy = gridCoord(yi);
        const int x0 = (cx > 0) ? cx - 1 : 0;
        const int x1 = (cx < kGridRes - 1) ? cx + 1 : kGridRes - 1;
        const int y0 = (cy > 0) ? cy - 1 : 0;
        const int y1 = (cy < kGridRes - 1) ? cy + 1 : kGridRes - 1;

        for (int gyCell = y0; gyCell <= y1; ++gyCell) {
            const int rowOff = gyCell * kGridRes;
            for (int gxCell = x0; gxCell <= x1; ++gxCell) {
                for (int16_t j = cellHead_[rowOff + gxCell]; j >= 0; j = nextInCell_[j]) {
                    if (j <= static_cast<int16_t>(i)) {
                        continue;  // Process every interacting pair (i, j) strictly once!
                    }
                    const float dx = x_[j] - xi;
                    const float dy = y_[j] - yi;
                    const float dz = z_[j] - zi;
                    const float d2 = dx * dx + dy * dy + dz * dz;
                    if (d2 >= kH2 || d2 < 1e-7f) {
                        continue;
                    }

                    const float invDist = fastInvSqrt(d2);
                    const float dist = d2 * invDist;
                    const float omq = 1.0f - dist * kInvH;
                    const float omq2 = omq * omq;
                    const float omq3 = omq2 * omq;

                    rho_[i] += omq2;
                    rho_[j] += omq2;
                    rhoNear_[i] += omq3;
                    rhoNear_[j] += omq3;

                    const float nx = dx * invDist;
                    const float ny = dy * invDist;
                    const float nz = dz * invDist;

                    // Inline Clavet viscosity impulse (applied to predicted positions immediately)
                    const float u = (vxi - vx_[j]) * nx +
                                    (vyi - vy_[j]) * ny +
                                    (vzi - vz_[j]) * nz;
                    if (u > 0.0f) {
                        const float imp = halfDt * omq * (kSigma * u + kBeta * u * u);
                        const float impDt = imp * dt;
                        x_[i] -= impDt * nx;
                        y_[i] -= impDt * ny;
                        z_[i] -= impDt * nz;
                        x_[j] += impDt * nx;
                        y_[j] += impDt * ny;
                        z_[j] += impDt * nz;
                    }

                    if (pairCount < kMaxPairs) {
                        pairs_[pairCount++] = ActivePair{
                            i, static_cast<uint16_t>(j), nx, ny, nz, omq};
                    }
                }
            }
        }
    }

    // 4 & 5. Multi-iteration cached-pair Double-Density Relaxation (zero sqrt, incompressible stack!)
    const float wallR2 = kWallRadius * kWallRadius;
    const float maxIterDisp2 = kMaxIterDisp * kMaxIterDisp;
    const float halfDt2 = 0.5f * dt2;

    for (int iter = 0; iter < kRelaxIters; ++iter) {
        if (iter > 0) {
            // Recompute densities from updated positions along cached pair normals (zero sqrt!)
            rho_.fill(0.0f);
            rhoNear_.fill(0.0f);
            for (size_t p = 0; p < pairCount; ++p) {
                ActivePair& ap = pairs_[p];
                const uint16_t i = ap.i;
                const uint16_t j = ap.j;
                const float dist = (x_[j] - x_[i]) * ap.nx +
                                   (y_[j] - y_[i]) * ap.ny +
                                   (z_[j] - z_[i]) * ap.nz;
                if (dist <= 0.0f) {
                    ap.omq = 1.0f;
                } else if (dist >= kH) {
                    ap.omq = 0.0f;
                    continue;
                } else {
                    ap.omq = 1.0f - dist * kInvH;
                }
                const float omq2 = ap.omq * ap.omq;
                const float omq3 = omq2 * ap.omq;
                rho_[i] += omq2;
                rho_[j] += omq2;
                rhoNear_[i] += omq3;
                rhoNear_[j] += omq3;
            }
        }

        for (uint16_t i = 0; i < kParticleCount; ++i) {
            const float excess = rho_[i] - kRestDensity;
            press_[i] = (excess > 0.0f) ? (kStiffness * excess) : 0.0f;
            pressNear_[i] = kNearStiffness * rhoNear_[i];
        }

        dispX_.fill(0.0f);
        dispY_.fill(0.0f);
        dispZ_.fill(0.0f);

        for (size_t p = 0; p < pairCount; ++p) {
            const ActivePair& ap = pairs_[p];
            if (ap.omq <= 0.0f) {
                continue;
            }
            const uint16_t i = ap.i;
            const uint16_t j = ap.j;
            const float omq = ap.omq;
            const float pSum = press_[i] + press_[j];
            const float pnSum = pressNear_[i] + pressNear_[j];
            const float D = halfDt2 * (pSum * omq + pnSum * omq * omq);

            const float dx = D * ap.nx;
            const float dy = D * ap.ny;
            const float dz = D * ap.nz;

            dispX_[j] += dx;
            dispY_[j] += dy;
            dispZ_[j] += dz;
            dispX_[i] -= dx;
            dispY_[i] -= dy;
            dispZ_[i] -= dz;
        }

        for (uint16_t i = 0; i < kParticleCount; ++i) {
            float ddx = dispX_[i];
            float ddy = dispY_[i];
            float ddz = dispZ_[i];
            const float dispLen2 = ddx * ddx + ddy * ddy + ddz * ddz;
            if (dispLen2 > maxIterDisp2) {
                const float s = kMaxIterDisp * fastInvSqrt(dispLen2);
                ddx *= s;
                ddy *= s;
                ddz *= s;
            }

            x_[i] += ddx;
            y_[i] += ddy;
            z_[i] += ddz;
            // Absorb 35% into prevPos for calm non-oscillatory hydrostatic column support
            prevX_[i] += ddx * 0.35f;
            prevY_[i] += ddy * 0.35f;
            prevZ_[i] += ddz * 0.35f;

            // Keep particles inside circular cylinder between iterations so pressure stacks upward!
            const float r2 = x_[i] * x_[i] + y_[i] * y_[i];
            if (r2 > wallR2) {
                const float invR = kWallRadius * fastInvSqrt(r2);
                x_[i] *= invR;
                y_[i] *= invR;
            }
            if (z_[i] < -kZHalf) z_[i] = -kZHalf;
            else if (z_[i] > kZHalf) z_[i] = kZHalf;
        }
    }

    // 6. XSPH neighbor velocity cohesion + curved-wall gliding + velocity update
    xsphX_.fill(0.0f);
    xsphY_.fill(0.0f);
    xsphZ_.fill(0.0f);
    for (size_t p = 0; p < pairCount; ++p) {
        const ActivePair& ap = pairs_[p];
        if (ap.omq <= 0.0f) {
            continue;
        }
        const uint16_t i = ap.i;
        const uint16_t j = ap.j;
        const float omq2 = ap.omq * ap.omq;
        const float dvx = (vx_[j] - vx_[i]) * omq2;
        const float dvy = (vy_[j] - vy_[i]) * omq2;
        const float dvz = (vz_[j] - vz_[i]) * omq2;
        xsphX_[i] += dvx;
        xsphY_[i] += dvy;
        xsphZ_[i] += dvz;
        xsphX_[j] -= dvx;
        xsphY_[j] -= dvy;
        xsphZ_[j] -= dvz;
    }

    const float invDt = 1.0f / dt;
    const float maxSpd2 = kMaxSpeed * kMaxSpeed;
    const float wallContactR2 = (kWallRadius - 0.004f) * (kWallRadius - 0.004f);

    for (uint16_t i = 0; i < kParticleCount; ++i) {
        float nvx = (x_[i] - prevX_[i]) * invDt;
        float nvy = (y_[i] - prevY_[i]) * invDt;
        float nvz = (z_[i] - prevZ_[i]) * invDt;

        const float invW = 0.08f / (1.0f + rho_[i]);
        nvx += xsphX_[i] * invW;
        nvy += xsphY_[i] * invW;
        nvz += xsphZ_[i] * invW;

        const float r2 = x_[i] * x_[i] + y_[i] * y_[i];
        if (r2 >= wallContactR2 && r2 > 1e-6f) {
            const float invR = fastInvSqrt(r2);
            const float wallNx = x_[i] * invR;
            const float wallNy = y_[i] * invR;
            const float vOut = nvx * wallNx + nvy * wallNy;
            if (vOut > 0.0f) {
                nvx -= 1.05f * vOut * wallNx;
                nvy -= 1.05f * vOut * wallNy;
            }
            nvx *= 0.985f;
            nvy *= 0.985f;
        }

        const float s2 = nvx * nvx + nvy * nvy + nvz * nvz;
        const float dampXY = (s2 < 0.08f) ? 0.955f : 0.994f;
        nvx *= dampXY;
        nvy *= dampXY;
        nvz *= 0.940f;

        if (s2 > maxSpd2) {
            const float scale = kMaxSpeed * fastInvSqrt(s2);
            nvx *= scale;
            nvy *= scale;
            nvz *= scale;
        }

        vx_[i] = nvx;
        vy_[i] = nvy;
        vz_[i] = nvz;
    }
}

void FluidEffect::publishSnapshot() {
    Snapshot& snap = snapshots_.back();
    snap.paletteIdx = paletteIdx_;

    int16_t minHy = kFieldHMax;
    int16_t maxHy = 0;

    constexpr float kHalfCx = static_cast<float>(kFieldW) * 0.5f;
    constexpr float kHalfCy = static_cast<float>(kFieldHMax) * 0.5f;

    for (uint16_t i = 0; i < kParticleCount; ++i) {
        const int16_t hx = static_cast<int16_t>(kHalfCx + x_[i] * kWorldToHalfPx + 0.5f);
        const int16_t hy = static_cast<int16_t>(kHalfCy + y_[i] * kWorldToHalfPx + 0.5f);

        const int depth = static_cast<int>((z_[i] + kZHalf) * (255.0f / (2.0f * kZHalf)));
        const float spd2 = vx_[i] * vx_[i] + vy_[i] * vy_[i];
        const int spd = (spd2 > 1e-4f) ? static_cast<int>(spd2 * fastInvSqrt(spd2) * 70.0f) : 0;
        const uint8_t energy = clampU8((spd * 3 + depth) >> 2);

        snap.particles[i] = RenderParticle{hx, hy, energy, 0};

        if (hy < minHy) minHy = hy;
        if (hy > maxHy) maxHy = hy;
    }

    snap.minHy = static_cast<int16_t>(std::max<int>(0, minHy - kSplatRadius - 1));
    snap.maxHy = static_cast<int16_t>(std::min<int>(kFieldHMax - 1, maxHy + kSplatRadius + 1));

    snapshots_.publish();
}

void FluidEffect::update(float dt, const board::ImuData& imu,
                         const board::TouchSnapshot& touch) {
    // Single crisp step per Core 1 tick (~8 ms -> 100-125 Hz real-time, no slow-mo spiral!)
    const float clampedDt = std::clamp(dt, 0.003f, 0.015f);
    stepPhysics(clampedDt, imu, touch);
    publishSnapshot();
}

void FluidEffect::beginFrame() {
    snapshots_.acquire();
    const uint8_t palIdx = snapshots_.front().paletteIdx;
    if (palIdx != cachedPaletteIdx_) {
        rebuildPaletteLut(palIdx);
    }
}

void FluidEffect::render(board::StripBuffer& strip) {
    std::memset(strip.pixels, 0,
                static_cast<size_t>(strip.width) * strip.height * sizeof(uint16_t));

    const Snapshot& snap = snapshots_.front();
    const int y0 = static_cast<int>(strip.yStart);
    const int hy0 = y0 >> 1;
    const int hHeight = static_cast<int>(strip.height) >> 1;
    const int hy1 = hy0 + hHeight;

    if (hy1 > snap.minHy && hy0 <= snap.maxHy) {
        const int fieldHy0 = hy0 - 1;
        const int fieldH = hHeight + 2;

        std::memset(densityField_.data(), 0,
                    static_cast<size_t>(fieldH) * kFieldW * sizeof(uint16_t));
        std::memset(energyField_.data(), 0,
                    static_cast<size_t>(hHeight) * kFieldW * sizeof(uint16_t));

        for (uint16_t i = 0; i < kParticleCount; ++i) {
            const RenderParticle& p = snap.particles[i];
            const int pyTop = static_cast<int>(p.hy) - kSplatRadius;
            const int pyBot = static_cast<int>(p.hy) + kSplatRadius;
            if (pyBot < fieldHy0 || pyTop >= fieldHy0 + fieldH) {
                continue;
            }

            const int clipY0 = std::max(fieldHy0, pyTop);
            const int clipY1 = std::min(fieldHy0 + fieldH - 1, pyBot);
            const uint32_t eWeight = p.energy;
            const int px = static_cast<int>(p.hx);

            for (int sy = clipY0; sy <= clipY1; ++sy) {
                const int ky = sy - pyTop;
                const int x0 = std::max(0, px + kernelSpanMin_[ky]);
                const int x1 = std::min(kFieldW - 1, px + kernelSpanMax_[ky]);
                if (x0 > x1) {
                    continue;
                }

                const uint8_t* __restrict kRow =
                    splatKernel_.data() + static_cast<size_t>(ky * kSplatSize + (x0 - (px - kSplatRadius)));
                uint16_t* __restrict dRow =
                    densityField_.data() + static_cast<size_t>(sy - fieldHy0) * kFieldW + x0;
                const int len = x1 - x0 + 1;

                if (sy >= hy0 && sy < hy1) {
                    uint16_t* __restrict eRow =
                        energyField_.data() + static_cast<size_t>(sy - hy0) * kFieldW + x0;
                    for (int k = 0; k < len; ++k) {
                        const uint16_t w = kRow[k];
                        dRow[k] = static_cast<uint16_t>(dRow[k] + w);
                        eRow[k] = static_cast<uint16_t>(eRow[k] + ((w * eWeight) >> 8));
                    }
                } else {
                    for (int k = 0; k < len; ++k) {
                        dRow[k] = static_cast<uint16_t>(dRow[k] + kRow[k]);
                    }
                }
            }
        }

        const uint16_t* __restrict shadeLut = shadeLut_.data();
        const uint16_t* __restrict edgeLut = edgeLut_.data();

        for (int hr = 0; hr < hHeight; ++hr) {
            const int hy = hy0 + hr;
            const int xMin = halfXMin_[hy];
            const int xMax = halfXMax_[hy];
            if (xMin > xMax) {
                continue;
            }

            const uint16_t* __restrict dPrev =
                densityField_.data() + static_cast<size_t>(hr) * kFieldW;
            const uint16_t* __restrict dCur =
                densityField_.data() + static_cast<size_t>(hr + 1) * kFieldW;
            const uint16_t* __restrict dNext =
                densityField_.data() + static_cast<size_t>(hr + 2) * kFieldW;
            const uint16_t* __restrict eCur =
                energyField_.data() + static_cast<size_t>(hr) * kFieldW;

            uint32_t* __restrict outRow0 = reinterpret_cast<uint32_t*>(
                strip.pixels + static_cast<size_t>(hr * 2) * strip.width);
            uint32_t* __restrict outRow1 = reinterpret_cast<uint32_t*>(
                strip.pixels + static_cast<size_t>(hr * 2 + 1) * strip.width);

            for (int hx = xMin; hx <= xMax; ++hx) {
                const uint16_t d = dCur[hx];
                if (d < kEdgeThreshold) {
                    continue;
                }

                uint16_t pixelBe;
                if (d < kSurfaceThreshold) {
                    pixelBe = edgeLut[(d - kEdgeThreshold) >> 1];
                } else {
                    const int gradX = static_cast<int>(dCur[hx + 1]) - static_cast<int>(dCur[hx - 1]);
                    const int gradY = static_cast<int>(dNext[hx]) - static_cast<int>(dPrev[hx]);
                    const int ndl = (gradX * kLightDx + gradY * kLightDy) >> 7;

                    const int depthDrop = std::min(7, static_cast<int>(d - kSurfaceThreshold) >> 6);
                    int shade = (15 - depthDrop) + ndl;
                    if (shade < 0) shade = 0;
                    else if (shade > 31) shade = 31;

                    int foam = static_cast<int>(eCur[hx]) >> 5;
                    if (foam > 15) foam = 15;

                    pixelBe = shadeLut[(foam << 5) | shade];
                }

                const uint32_t pair = (static_cast<uint32_t>(pixelBe) << 16) | pixelBe;
                outRow0[hx] = pair;
                outRow1[hx] = pair;
            }
        }
    }

    // Crisp full-resolution 466x466 circular crystal rim (2 px)
    for (uint16_t row = 0; row < strip.height; ++row) {
        const int y = y0 + static_cast<int>(row);
        const int xL = fullXMin_[y];
        const int xR = fullXMax_[y];
        if (xL > xR) {
            continue;
        }
        uint16_t* outLine = strip.pixels + static_cast<size_t>(row) * strip.width;
        const int inL = rimInnerMin_[y];
        const int inR = rimInnerMax_[y];
        if (inL > inR) {
            for (int x = xL; x <= xR; ++x) {
                outLine[x] = rimColorBe_;
            }
        } else {
            for (int x = xL; x < inL; ++x) {
                outLine[x] = rimColorBe_;
            }
            for (int x = inR + 1; x <= xR; ++x) {
                outLine[x] = rimColorBe_;
            }
        }
    }
}

}  // namespace effects
