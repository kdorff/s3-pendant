#include "effects/shader_flame_effect.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace effects {

namespace {

// Fallback "wearer UP" direction in native panel coords when pendant lies flat face-up
#if defined(CONFIG_BOARD_ORIENT_USB_DOWN)
constexpr float kDefaultUpX = +1.0f;
constexpr float kDefaultUpY = 0.0f;
#elif defined(CONFIG_BOARD_ORIENT_USB_UP)
constexpr float kDefaultUpX = -1.0f;
constexpr float kDefaultUpY = 0.0f;
#elif defined(CONFIG_BOARD_ORIENT_USB_RIGHT)
constexpr float kDefaultUpX = 0.0f;
constexpr float kDefaultUpY = +1.0f;
#else  // CONFIG_BOARD_ORIENT_USB_LEFT
constexpr float kDefaultUpX = 0.0f;
constexpr float kDefaultUpY = -1.0f;
#endif

struct ShaderStop {
    uint8_t pos;
    uint8_t r, g, b;
};

struct ShaderPalette {
    ShaderStop stops[5];
};

// Crisp blackbody palettes with pure #000000 background below threshold
constexpr ShaderPalette kPalettes[] = {
    // 0: Classic Campfire
    {{{28, 0, 0, 0}, {68, 155, 12, 0}, {132, 255, 78, 0}, {198, 255, 206, 28}, {255, 255, 254, 236}}},
    // 1: Blue Plasma Torch
    {{{28, 0, 0, 0}, {68, 0, 28, 160}, {132, 16, 124, 255}, {198, 88, 236, 255}, {255, 238, 252, 255}}},
    // 2: Wildfire Emerald
    {{{28, 0, 0, 0}, {68, 0, 102, 28}, {132, 20, 224, 66}, {198, 166, 255, 74}, {255, 244, 255, 222}}},
    // 3: Arcane Violet
    {{{28, 0, 0, 0}, {68, 82, 0, 148}, {132, 194, 26, 252}, {198, 255, 116, 228}, {255, 255, 238, 255}}},
    // 4: Soul / Ghost Flame
    {{{28, 0, 0, 0}, {68, 10, 72, 90}, {132, 38, 190, 212}, {198, 158, 242, 250}, {255, 248, 254, 255}}},
};

constexpr size_t kNumPalettes = sizeof(kPalettes) / sizeof(kPalettes[0]);

inline uint8_t clampU8(int v) noexcept {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return static_cast<uint8_t>(v);
}

// Deterministic tileable hash for periodic lattice value noise
inline float hashTile(int x, int y, int period, uint32_t seed) noexcept {
    const uint32_t ux = static_cast<uint32_t>(((x % period) + period) % period);
    const uint32_t uy = static_cast<uint32_t>(((y % period) + period) % period);
    uint32_t h = ux * 374761393U + uy * 668265263U + seed * 1442695041U;
    h = (h ^ (h >> 13)) * 1274126177U;
    h ^= (h >> 16);
    return static_cast<float>(h & 0xFFFFU) / 65535.0f;
}

inline float smoothTileNoise(float fx, float fy, int period, uint32_t seed) noexcept {
    const float sx = fx * static_cast<float>(period);
    const float sy = fy * static_cast<float>(period);
    const int ix = static_cast<int>(std::floor(sx));
    const int iy = static_cast<int>(std::floor(sy));
    const float tx = sx - static_cast<float>(ix);
    const float ty = sy - static_cast<float>(iy);
    // Quintic smoothstep for C2-continuous silk-smooth noise
    const float ux = tx * tx * tx * (tx * (tx * 6.0f - 15.0f) + 10.0f);
    const float uy = ty * ty * ty * (ty * (ty * 6.0f - 15.0f) + 10.0f);

    const float v00 = hashTile(ix, iy, period, seed);
    const float v10 = hashTile(ix + 1, iy, period, seed);
    const float v01 = hashTile(ix, iy + 1, period, seed);
    const float v11 = hashTile(ix + 1, iy + 1, period, seed);

    const float a = v00 + (v10 - v00) * ux;
    const float b = v01 + (v11 - v01) * ux;
    return a + (b - a) * uy;
}

// Fast bilinear lookup into 64x64 tileable noise texture using Q4 fixed-point coords (4 frac bits)
inline int sampleNoiseQ4(const uint8_t* __restrict tex, int uQ4, int vQ4) noexcept {
    const int iu = (uQ4 >> 4) & 63;
    const int iv = (vQ4 >> 4) & 63;
    const int iu1 = (iu + 1) & 63;
    const int iv1 = (iv + 1) & 63;
    const int fu = uQ4 & 15;
    const int fv = vQ4 & 15;
    const int ifu = 16 - fu;
    const int ifv = 16 - fv;

    const int row0 = iv << 6;
    const int row1 = iv1 << 6;
    const int top = tex[row0 + iu] * ifu + tex[row0 + iu1] * fu;
    const int bot = tex[row1 + iu] * ifu + tex[row1 + iu1] * fu;
    return (top * ifv + bot * fv) >> 8;  // Returns 0..255
}

}  // namespace

void ShaderFlameEffect::init(const core::CircleGeometry& geom) {
    geom_ = geom;
    upX_ = kDefaultUpX;
    upY_ = kDefaultUpY;
    buildStaticLuts();
    rebuildPaletteLut(paletteIdx_);

    Snapshot initSnap;
    initSnap.upX = upX_;
    initSnap.upY = upY_;
    initSnap.paletteIdx = paletteIdx_;
    snapshots_.reset(initSnap);
}

void ShaderFlameEffect::buildStaticLuts() {
    // 1. Precompute smooth periodic 64x64 noise texture (4 KB -> 100% L1 D-cache resident!)
    for (int y = 0; y < kNoiseSize; ++y) {
        const float fy = static_cast<float>(y) / static_cast<float>(kNoiseSize);
        for (int x = 0; x < kNoiseSize; ++x) {
            const float fx = static_cast<float>(x) / static_cast<float>(kNoiseSize);
            const float n =
                0.62f * smoothTileNoise(fx, fy, 4, 11U) +
                0.38f * smoothTileNoise(fx, fy, 8, 29U);
            noiseTex_[static_cast<size_t>(y * kNoiseSize + x)] =
                clampU8(static_cast<int>(n * 255.0f + 0.5f));
        }
    }

    // 1b. Precompute Q8 inverse tapered torch cone width (eliminates per-pixel integer division)
    for (int h = 0; h < 256; ++h) {
        const int coneW = std::max(20, 98 - ((h * 58) >> 8));
        invConeLut_[h] = static_cast<uint16_t>((128 << 8) / coneW);
    }

    // 2. Half-res circular viewport bounds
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
            halfXMin_[hy] = static_cast<int16_t>(std::max(0, hCx - span));
            halfXMax_[hy] = static_cast<int16_t>(std::min(kFieldW - 1, hCx + span));
        }
    }
}

void ShaderFlameEffect::rebuildPaletteLut(uint8_t paletteIdx) {
    const ShaderPalette& def = kPalettes[paletteIdx % kNumPalettes];
    cachedPaletteIdx_ = paletteIdx;

    for (int i = 0; i < 256; ++i) {
        if (i <= def.stops[0].pos) {
            colorLut_[i] = board::kColorBlack;
            continue;
        }
        int seg = 0;
        while (seg < 3 && i > def.stops[seg + 1].pos) {
            ++seg;
        }
        const ShaderStop& a = def.stops[seg];
        const ShaderStop& b = def.stops[seg + 1];
        const int span = std::max(1, static_cast<int>(b.pos) - static_cast<int>(a.pos));
        const int t = std::clamp(i - static_cast<int>(a.pos), 0, span);
        const uint8_t r = clampU8(a.r + ((static_cast<int>(b.r) - a.r) * t) / span);
        const uint8_t g = clampU8(a.g + ((static_cast<int>(b.g) - a.g) * t) / span);
        const uint8_t bCol = clampU8(a.b + ((static_cast<int>(b.b) - a.b) * t) / span);
        colorLut_[i] = board::rgb565Be(r, g, bCol);
    }
}

void ShaderFlameEffect::onActivate() {
    stoke_ = 0.75f;
}

void ShaderFlameEffect::onAction(core::EffectAction action) {
    if (action == core::EffectAction::CycleVariant) {
        paletteIdx_ = static_cast<uint8_t>((paletteIdx_ + 1) % kNumPalettes);
        stoke_ = 1.0f;
    }
}

void ShaderFlameEffect::update(float dt, const board::ImuData& imu,
                               const board::TouchSnapshot& touch) {
    dt = std::clamp(dt, 0.002f, 0.04f);

    if (imu.valid) {
        const float gMagXY = std::hypot(imu.ax, imu.ay);
        float targetUpX = kDefaultUpX;
        float targetUpY = kDefaultUpY;
        if (gMagXY > 0.22f) {
            targetUpX = -imu.ax / gMagXY;
            targetUpY = -imu.ay / gMagXY;
        }
        const float blend = 1.0f - std::exp(-8.0f * dt);
        upX_ += (targetUpX - upX_) * blend;
        upY_ += (targetUpY - upY_) * blend;
        const float uLen = std::hypot(upX_, upY_);
        if (uLen > 1e-4f) {
            upX_ /= uLen;
            upY_ /= uLen;
        }

        if (!imuInit_) {
            prevAx_ = imu.ax;
            prevAy_ = imu.ay;
            prevAz_ = imu.az;
            imuInit_ = true;
        } else {
            const float dAx = imu.ax - prevAx_;
            const float dAy = imu.ay - prevAy_;
            const float dAz = imu.az - prevAz_;
            prevAx_ = imu.ax;
            prevAy_ = imu.ay;
            prevAz_ = imu.az;
            const float jerk = std::sqrt(dAx * dAx + dAy * dAy + dAz * dAz);
            if (jerk > 0.35f) {
                stoke_ = std::min(1.0f, stoke_ + jerk * 0.40f);
            }
        }
    }

    if (touch.pressed) {
        stoke_ = std::min(1.0f, stoke_ + 1.2f * dt);
    }
    stoke_ *= std::exp(-2.0f * dt);

    // Advance continuous upward flame scroll speed (faster when stoked!)
    scrollT_ += dt * (22.0f + 14.0f * stoke_);
    if (scrollT_ > 4096.0f) {
        scrollT_ -= 4096.0f;
    }

    Snapshot& out = snapshots_.back();
    out.upX = upX_;
    out.upY = upY_;
    out.scrollT = scrollT_;
    out.stoke = stoke_;
    out.touchActive = touch.pressed;
    out.touchHx = static_cast<int16_t>(touch.x >> 1);
    out.touchHy = static_cast<int16_t>(touch.y >> 1);
    out.paletteIdx = paletteIdx_;
    snapshots_.publish();
}

void ShaderFlameEffect::beginFrame() {
    snapshots_.acquire();
    const uint8_t palIdx = snapshots_.front().paletteIdx;
    if (palIdx != cachedPaletteIdx_) {
        rebuildPaletteLut(palIdx);
    }
}

void ShaderFlameEffect::render(board::StripBuffer& strip) {
    // Pure black AMOLED background
    std::memset(strip.pixels, 0,
                static_cast<size_t>(strip.width) * strip.height * sizeof(uint16_t));

    const Snapshot& s = snapshots_.front();
    const uint8_t* __restrict noise = noiseTex_.data();
    const uint16_t* __restrict lut = colorLut_.data();

    const int y0 = static_cast<int>(strip.yStart);
    const int hy0 = y0 >> 1;
    const int hHeight = static_cast<int>(strip.height) >> 1;

    // Fixed-point Q8 basis vectors for flame coordinates:
    // alongUp in [-116..+116] (bottom -> top of pendant), lateral in [-116..+116]
    const int upXQ8 = static_cast<int>(s.upX * 256.0f);
    const int upYQ8 = static_cast<int>(s.upY * 256.0f);
    const int rightXQ8 = -upYQ8;
    const int rightYQ8 = upXQ8;

    // Upward scroll offsets in Q4 texture coordinates (4 fractional bits)
    const int scroll1Q4 = static_cast<int>(s.scrollT * 16.0f);
    const int scroll2Q4 = static_cast<int>(s.scrollT * 27.0f);
    const int scroll3Q4 = static_cast<int>(s.scrollT * 41.0f);
    const int stokeBoost = static_cast<int>(s.stoke * 48.0f);

    const bool touchOn = s.touchActive;
    const int tHx = static_cast<int>(s.touchHx);
    const int tHy = static_cast<int>(s.touchHy);

    constexpr int kHCx = kFieldW / 2;      // 116
    constexpr int kHCy = kFieldHMax / 2;   // 116

    for (int hr = 0; hr < hHeight; ++hr) {
        const int hy = hy0 + hr;
        const int xMin = halfXMin_[hy];
        const int xMax = halfXMax_[hy];
        if (xMin > xMax) {
            continue;
        }

        uint32_t* __restrict outRow0 = reinterpret_cast<uint32_t*>(
            strip.pixels + static_cast<size_t>(hr * 2) * strip.width);
        uint32_t* __restrict outRow1 = reinterpret_cast<uint32_t*>(
            strip.pixels + static_cast<size_t>(hr * 2 + 1) * strip.width);

        const int relY = hy - kHCy;
        const int startRelX = xMin - kHCx;

        // Linear fixed-point stepping along scanline (zero multiplies for rotation per pixel!)
        int alongQ8 = startRelX * upXQ8 + relY * upYQ8;
        int latQ8 = startRelX * rightXQ8 + relY * rightYQ8;

        for (int hx = xMin; hx <= xMax; ++hx, alongQ8 += upXQ8, latQ8 += rightXQ8) {
            // Normalize height h in [0..232]: 0 = bottom rim, 232 = top rim
            int h = (alongQ8 >> 8) + 116;
            if (h < 0) h = 0;
            else if (h > 255) h = 255;
            const int lat = latQ8 >> 8;

            // Compute smooth torch envelope: full hot base along bottom, tapering toward tall crown
            const int absLat = (lat < 0) ? -lat : lat;
            const int latNorm = (absLat * static_cast<int>(invConeLut_[h])) >> 8;
            const int radialPenalty = (latNorm * latNorm) >> 6;  // 0..256+

            // Height fade: blazing core at bottom, tapering cleanly with black headroom at top
            int baseShape = 252 + stokeBoost - ((h * 305) >> 8) - ((radialPenalty * 165) >> 8);

            // Optional touch flare injects a warm glowing pocket around fingertip
            if (touchOn) {
                const int dtx = hx - tHx;
                const int dty = hy - tHy;
                const int td2 = dtx * dtx + dty * dty;
                if (td2 < 900) {  // 30 half-res px = 60 full-res px radius
                    baseShape += (900 - td2) >> 3;
                }
            }

            // Early-out skip for dark upper corners (pure #000000 AMOLED black!)
            if (baseShape < -56) {
                continue;
            }

            // 3-Octave Domain-Warped FBM in Q4 texture coordinates (zero divides!)
            const int u1 = lat * 5;
            const int v1 = h * 3 - scroll1Q4;
            const int n1 = sampleNoiseQ4(noise, u1, v1);

            // Domain warp: swirl horizontal UV stronger as height rises -> curling licking tongues!
            const int warpAmp = 24 + (h >> 1);
            const int warpU = ((n1 - 128) * warpAmp) >> 6;
            const int warpV = ((n1 - 128) * warpAmp) >> 7;

            const int n2 = sampleNoiseQ4(noise, lat * 10 + warpU, h * 6 - scroll2Q4 + warpV);
            const int n3 = sampleNoiseQ4(noise, lat * 19 - (warpU >> 1), h * 12 - scroll3Q4);

            // Weighted 3-octave FBM (power-of-2 shift >> 3, zero division!)
            const int fbm = (n1 * 4 + n2 * 3 + n3) >> 3;  // 0..255
            const int noiseWeight = 108 + ((h * 140) >> 8);
            int flameVal = baseShape + (((fbm - 120) * noiseWeight) >> 7);

            if (flameVal <= 28) {
                continue;  // Pure #000000 AMOLED black
            }
            if (flameVal > 255) {
                flameVal = 255;
            }

            const uint16_t c = lut[flameVal];
            const uint32_t pair = (static_cast<uint32_t>(c) << 16) | c;
            outRow0[hx] = pair;
            outRow1[hx] = pair;
        }
    }
}

}  // namespace effects
