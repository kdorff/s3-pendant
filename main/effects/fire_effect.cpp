#include "effects/fire_effect.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace effects {

namespace {

constexpr float kPi = 3.14159265f;
constexpr float kTwoPi = 6.2831853f;
constexpr float kDegToRad = kPi / 180.0f;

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

struct FireStop {
    uint8_t pos;
    uint8_t r, g, b;
};

struct FirePaletteDef {
    FireStop stops[5];
};

// 5 AMOLED blackbody fire palettes: heat 0..34 is pure #000000 black for zero background draw
constexpr FirePaletteDef kPalettes[] = {
    // 0: Classic Campfire (black -> deep ember red -> blazing orange -> gold -> white-yellow core)
    {{{34, 0, 0, 0}, {74, 145, 10, 0}, {136, 250, 74, 0}, {198, 255, 198, 24}, {255, 255, 252, 232}}},
    // 1: Blue Plasma Torch (black -> deep cobalt -> electric blue -> vivid cyan -> ice white)
    {{{34, 0, 0, 0}, {74, 0, 26, 150}, {136, 16, 118, 255}, {198, 86, 232, 255}, {255, 236, 252, 255}}},
    // 2: Wildfire Emerald (black -> dark forest -> bright emerald -> neon lime -> pale yellow-white)
    {{{34, 0, 0, 0}, {74, 0, 96, 26}, {136, 18, 218, 62}, {198, 162, 255, 68}, {255, 242, 255, 218}}},
    // 3: Arcane Violet (black -> deep indigo -> vibrant violet -> hot magenta -> lavender-white)
    {{{34, 0, 0, 0}, {74, 78, 0, 138}, {136, 188, 24, 248}, {198, 255, 110, 224}, {255, 255, 236, 255}}},
    // 4: Soul / Ghost Flame (black -> cold slate-teal -> spectral cyan -> frost -> white)
    {{{34, 0, 0, 0}, {74, 10, 68, 84}, {136, 36, 184, 206}, {198, 154, 240, 248}, {255, 246, 253, 255}}},
};

constexpr size_t kNumPalettes = sizeof(kPalettes) / sizeof(kPalettes[0]);

inline uint8_t clampU8(int v) noexcept {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return static_cast<uint8_t>(v);
}

}  // namespace

uint32_t FireEffect::nextRand() {
    uint32_t x = rng_;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng_ = x;
    return x;
}

float FireEffect::nextRand01() {
    return static_cast<float>(nextRand() & 0x00FFFFFFU) / static_cast<float>(0x01000000U);
}

void FireEffect::init(const core::CircleGeometry& geom) {
    geom_ = geom;
    upX_ = kDefaultUpX;
    upY_ = kDefaultUpY;
    buildStaticLuts();
    rebuildPaletteLut(paletteIdx_);

    // Seed puffs staggered through their lifetimes so fire is roaring immediately on frame 1
    for (auto& p : puffs_) {
        spawnPuff(p, upX_, upY_, false, 0.0f, 0.0f);
        const float advance = nextRand01() * 0.65f;
        p.x += p.vx * advance + upX_ * (140.0f * advance);
        p.y += p.vy * advance + upY_ * (140.0f * advance);
        p.life = std::max(0.05f, 1.0f - advance * p.decay);
    }
    for (auto& e : embers_) {
        e.life = 0.0f;
    }

    Snapshot initSnap;
    initSnap.paletteIdx = paletteIdx_;
    snapshots_.reset(initSnap);
}

void FireEffect::buildStaticLuts() {
    // 1. Precompute 3 quartic metaball splat kernels + exact non-zero row spans (branchless!)
    for (int k = 0; k < 3; ++k) {
        SplatKernel& sk = kernels_[k];
        sk.radius = kRadii[k];
        sk.size = sk.radius * 2 + 1;
        sk.weights.fill(0);
        const float invR2 = 1.0f / static_cast<float>(sk.radius * sk.radius);

        for (int dy = -sk.radius; dy <= sk.radius; ++dy) {
            const int ky = dy + sk.radius;
            int8_t minDx = static_cast<int8_t>(sk.radius + 1);
            int8_t maxDx = static_cast<int8_t>(-(sk.radius + 1));
            for (int dx = -sk.radius; dx <= sk.radius; ++dx) {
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
                sk.weights[static_cast<size_t>(ky * sk.size + (dx + sk.radius))] = val;
            }
            sk.spanMin[ky] = minDx;
            sk.spanMax[ky] = maxDx;
        }
    }

    // 2. Precompute half-res circular viewport bounds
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

void FireEffect::rebuildPaletteLut(uint8_t paletteIdx) {
    const FirePaletteDef& def = kPalettes[paletteIdx % kNumPalettes];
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
        const FireStop& a = def.stops[seg];
        const FireStop& b = def.stops[seg + 1];
        const int span = std::max(1, static_cast<int>(b.pos) - static_cast<int>(a.pos));
        const int t = std::clamp(i - static_cast<int>(a.pos), 0, span);
        const uint8_t r = clampU8(a.r + ((static_cast<int>(b.r) - a.r) * t) / span);
        const uint8_t g = clampU8(a.g + ((static_cast<int>(b.g) - a.g) * t) / span);
        const uint8_t bCol = clampU8(a.b + ((static_cast<int>(b.b) - a.b) * t) / span);
        colorLut_[i] = board::rgb565Be(r, g, bCol);
    }
}

void FireEffect::spawnPuff(PuffSim& p, float upX, float upY, bool atTouch, float tx, float ty) {
    const float r0 = nextRand01();
    const float r1 = nextRand01();
    const float r2 = nextRand01();

    // Tangent vector perpendicular to true-up
    const float rightX = -upY;
    const float rightY = upX;

    if (atTouch) {
        p.x = tx + (r0 - 0.5f) * 26.0f;
        p.y = ty + (r1 - 0.5f) * 26.0f;
        p.vx = upX * (135.0f + r2 * 95.0f) + rightX * ((r0 - 0.5f) * 80.0f);
        p.vy = upY * (135.0f + r2 * 95.0f) + rightY * ((r0 - 0.5f) * 80.0f);
        p.life = 0.72f + r1 * 0.28f;
        p.decay = 1.35f + r2 * 0.65f;
        p.heatBias = 1.0f;
    } else {
        // Curved bottom brazier hugging the lower ~124-degree arc opposite true-up
        const float centered = (r0 + r1 - 1.0f);  // Triangular in [-1, +1]
        const float arcAngle = centered * 1.08f;   // ±62 deg around bottom
        const float rimR = 202.0f + (r2 - 0.5f) * 28.0f;

        // Bottom direction is (-upX, -upY)
        const float cosA = std::cos(arcAngle);
        const float sinA = std::sin(arcAngle);
        const float dirX = -upX * cosA + rightX * sinA;
        const float dirY = -upY * cosA + rightY * sinA;

        p.x = static_cast<float>(geom_.cx) + dirX * rimR;
        p.y = static_cast<float>(geom_.cy) + dirY * rimR;

        // Tall, bold roaring tongues reaching 75-90% up the pendant
        const float centerBoost = 1.0f - std::fabs(centered) * 0.40f;
        const float launchSpd = (195.0f + r2 * 165.0f) * centerBoost * (1.0f + 0.45f * stokeEnergy_);
        p.vx = upX * launchSpd + rightX * ((nextRand01() - 0.5f) * 70.0f);
        p.vy = upY * launchSpd + rightY * ((nextRand01() - 0.5f) * 70.0f);

        p.life = 1.0f;
        p.decay = (0.68f + nextRand01() * 0.68f) / (0.68f + 0.48f * centerBoost);
        p.heatBias = 0.85f + 0.15f * centerBoost;
    }
    p.phase = nextRand01() * kTwoPi;
}

void FireEffect::spawnEmber(float px, float py, float upX, float upY, float boost) {
    size_t slot = 0;
    float minLife = 2.0f;
    for (size_t i = 0; i < kNumEmbers; ++i) {
        if (embers_[i].life <= 0.0f) {
            slot = i;
            break;
        }
        if (embers_[i].life < minLife) {
            minLife = embers_[i].life;
            slot = i;
        }
    }

    const float rightX = -upY;
    const float rightY = upX;
    const float r0 = nextRand01();
    const float r1 = nextRand01();

    EmberSim& e = embers_[slot];
    e.x = px;
    e.y = py;
    const float upSpd = (175.0f + r0 * 165.0f) * boost;
    const float latSpd = (r1 - 0.5f) * 110.0f;
    e.vx = upX * upSpd + rightX * latSpd;
    e.vy = upY * upSpd + rightY * latSpd;
    e.life = 0.70f + nextRand01() * 0.45f;
    e.phase = nextRand01() * kTwoPi;
}

void FireEffect::onActivate() {
    stokeEnergy_ = 0.90f;
    for (int i = 0; i < 8; ++i) {
        const float lat = (nextRand01() - 0.5f) * 170.0f;
        const float px = 233.0f - upX_ * 145.0f - upY_ * lat;
        const float py = 233.0f - upY_ * 145.0f + upX_ * lat;
        spawnEmber(px, py, upX_, upY_, 1.35f);
    }
}

void FireEffect::onAction(core::EffectAction action) {
    if (action == core::EffectAction::CycleVariant) {
        paletteIdx_ = static_cast<uint8_t>((paletteIdx_ + 1) % kNumPalettes);
        stokeEnergy_ = 1.0f;
        for (int i = 0; i < 12; ++i) {
            const float lat = (nextRand01() - 0.5f) * 190.0f;
            const float px = 233.0f - upX_ * 150.0f - upY_ * lat;
            const float py = 233.0f - upY_ * 150.0f + upX_ * lat;
            spawnEmber(px, py, upX_, upY_, 1.55f);
        }
    }
}

void FireEffect::update(float dt, const board::ImuData& imu,
                        const board::TouchSnapshot& touch) {
    dt = std::clamp(dt, 0.002f, 0.030f);
    time_ += dt;

    float gyroSwirl = 0.0f;
    float gustX = 0.0f;
    float gustY = 0.0f;

    // 1. True 360-degree IMU candle buoyancy + motion wind gusts + gyro vortex whip
    if (imu.valid) {
        const float gMagXY = std::hypot(imu.ax, imu.ay);
        float targetUpX = kDefaultUpX;
        float targetUpY = kDefaultUpY;
        if (gMagXY > 0.22f) {
            // Fire rises strictly opposite gravity!
            targetUpX = -imu.ax / gMagXY;
            targetUpY = -imu.ay / gMagXY;
        }
        const float blend = 1.0f - std::exp(-9.0f * dt);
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
            // Acceleration gusts whip the flame sideways opposite hand movement
            gustX = std::clamp(-dAx * 420.0f, -260.0f, 260.0f);
            gustY = std::clamp(-dAy * 420.0f, -260.0f, 260.0f);

            if (jerk > 0.30f) {
                stokeEnergy_ = std::min(1.0f, stokeEnergy_ + jerk * 0.45f);
                if (jerk > 0.60f) {
                    const float lat = (nextRand01() - 0.5f) * 160.0f;
                    const float px = 233.0f - upX_ * 140.0f - upY_ * lat;
                    const float py = 233.0f - upY_ * 140.0f + upX_ * lat;
                    spawnEmber(px, py, upX_, upY_, 1.35f);
                }
            }
        }

        // Deadbanded gyro Z whips flame tongues into a spiral when twisting the pendant
        if (std::fabs(imu.gz) > 4.0f) {
            gyroSwirl = std::clamp(imu.gz * kDegToRad, -8.0f, 8.0f) * 1.15f;
        }
    }
    stokeEnergy_ *= std::exp(-2.0f * dt);

    // 2. Touch finger ignition & flame stirring
    float tvx = 0.0f;
    float tvy = 0.0f;
    if (touch.pressed) {
        const float tx = static_cast<float>(touch.x);
        const float ty = static_cast<float>(touch.y);
        if (hadTouch_) {
            tvx = std::clamp((tx - lastTx_) / dt, -520.0f, 520.0f);
            tvy = std::clamp((ty - lastTy_) / dt, -520.0f, 520.0f);
        }
        hadTouch_ = true;
        lastTx_ = tx;
        lastTy_ = ty;
        stokeEnergy_ = std::min(1.0f, stokeEnergy_ + 1.4f * dt);
        if ((nextRand() & 3U) == 0U) {
            spawnEmber(tx, ty, upX_, upY_, 1.25f);
        }
    } else {
        hadTouch_ = false;
    }

    const float rightX = -upY_;
    const float rightY = upX_;
    const float buoyancy = 355.0f * (1.0f + 0.42f * stokeEnergy_);
    const float cx = static_cast<float>(geom_.cx);
    const float cy = static_cast<float>(geom_.cy);

    // 3. Step buoyant flame puffs with analytical curl-vortex turbulence + thermal entrainment
    int touchSpawnsBudget = touch.pressed ? 3 : 0;

    for (auto& p : puffs_) {
        p.life -= p.decay * dt;
        if (p.life <= 0.0f) {
            const bool spawnAtTouch = (touchSpawnsBudget > 0);
            if (spawnAtTouch) {
                --touchSpawnsBudget;
            }
            spawnPuff(p, upX_, upY_, spawnAtTouch, lastTx_, lastTy_);
            continue;
        }

        // Project puff position into flame-aligned (alongUp, lateral) coordinates
        const float relX = p.x - cx;
        const float relY = p.y - cy;
        const float alongUp = relX * upX_ + relY * upY_;      // -220 (bottom) .. +220 (top)
        const float lateral = relX * rightX + relY * rightY;  // -220 .. +220

        // Multi-frequency curling vortex flicker (stronger as puffs rise higher!)
        const float heightFrac = std::clamp((alongUp + 210.0f) / 420.0f, 0.0f, 1.0f);
        const float curlAmp = (110.0f + 240.0f * heightFrac) * (1.0f + 0.35f * stokeEnergy_);
        const float curlLat =
            std::sin(alongUp * 0.024f - time_ * 7.2f + p.phase) * 0.65f +
            std::cos(lateral * 0.032f + time_ * 10.4f + p.phase * 1.7f) * 0.35f;

        // Thermal entrainment: gentler inward pinch keeps flames wide and lush while tapering tips
        const float pinch = -lateral * (1.15f + 1.25f * heightFrac);

        // Gyro tangential whip + acceleration gust
        const float swirlX = -gyroSwirl * relY;
        const float swirlY = gyroSwirl * relX;

        const float ax = upX_ * buoyancy + rightX * (curlLat * curlAmp + pinch) + swirlX + gustX;
        const float ay = upY_ * buoyancy + rightY * (curlLat * curlAmp + pinch) + swirlY + gustY;

        p.vx += ax * dt;
        p.vy += ay * dt;

        // Finger stir wakes
        if (touch.pressed) {
            const float dx = p.x - lastTx_;
            const float dy = p.y - lastTy_;
            const float d2 = dx * dx + dy * dy;
            if (d2 < 6400.0f && d2 > 4.0f) {  // 80 px radius
                const float w = 1.0f - (std::sqrt(d2) / 80.0f);
                p.vx += (tvx - p.vx) * (6.0f * w * dt);
                p.vy += (tvy - p.vy) * (6.0f * w * dt);
            }
        }

        // Light aerodynamic drag keeps motion fluid and curling
        const float drag = std::exp(-1.55f * dt);
        p.vx *= drag;
        p.vy *= drag;

        p.x += p.vx * dt;
        p.y += p.vy * dt;

        // Soft containment inside the circular glass bezel
        const float nx = p.x - cx;
        const float ny = p.y - cy;
        const float r2 = nx * nx + ny * ny;
        if (r2 > 220.0f * 220.0f) {
            const float invR = 220.0f / std::sqrt(r2);
            p.x = cx + nx * invR;
            p.y = cy + ny * invR;
            // Cool quickly if pressed into upper glass
            if (alongUp > 40.0f) {
                p.life -= dt * 1.4f;
            }
        }
    }

    // 4. Spawn & step crisp full-resolution rising embers
    if ((nextRand() & 15U) == 0U) {
        const float lat = (nextRand01() - 0.5f) * 150.0f;
        const float px = cx - upX_ * 135.0f + rightX * lat;
        const float py = cy - upY_ * 135.0f + rightY * lat;
        spawnEmber(px, py, upX_, upY_, 1.0f + 0.45f * stokeEnergy_);
    }

    for (auto& e : embers_) {
        if (e.life <= 0.0f) {
            continue;
        }
        e.life -= dt * 0.72f;
        if (e.life <= 0.0f) {
            e.life = 0.0f;
            continue;
        }
        const float flutter = std::sin(time_ * 9.5f + e.phase) * 95.0f;
        const float relX = e.x - cx;
        const float relY = e.y - cy;
        e.vx += (upX_ * 115.0f + rightX * flutter - gyroSwirl * relY + gustX * 0.5f - e.vx * 1.2f) * dt;
        e.vy += (upY_ * 115.0f + rightY * flutter + gyroSwirl * relX + gustY * 0.5f - e.vy * 1.2f) * dt;
        e.x += e.vx * dt;
        e.y += e.vy * dt;

        const float dx = e.x - cx;
        const float dy = e.y - cy;
        if (dx * dx + dy * dy > 226.0f * 226.0f) {
            e.life = 0.0f;
        }
    }

    // 5. Publish compact immutable snapshot into TripleBuffer (only ~1.3 KB!)
    Snapshot& snap = snapshots_.back();
    snap.paletteIdx = paletteIdx_;

    int16_t minHy = kFieldHMax;
    int16_t maxHy = 0;

    for (uint16_t i = 0; i < kNumPuffs; ++i) {
        const PuffSim& p = puffs_[i];
        const int16_t hx = static_cast<int16_t>(p.x * 0.5f + 0.5f);
        const int16_t hy = static_cast<int16_t>(p.y * 0.5f + 0.5f);

        // Smooth fade-in at ignition + natural cooling taper -> shrinking metaball wisps!
        const float env = (p.life > 0.88f) ? ((1.0f - p.life) / 0.12f) : p.life;
        const uint8_t heat = clampU8(static_cast<int>(env * p.heatBias * 255.0f));
        const uint8_t sizeIdx = (p.life > 0.62f) ? 0U : ((p.life > 0.28f) ? 1U : 2U);

        snap.puffs[i] = RenderPuff{hx, hy, heat, sizeIdx};
        if (heat > 8) {
            const int r = kRadii[sizeIdx];
            if (hy - r < minHy) minHy = static_cast<int16_t>(hy - r);
            if (hy + r > maxHy) maxHy = static_cast<int16_t>(hy + r);
        }
    }

    snap.minHy = static_cast<int16_t>(std::max<int>(0, minHy));
    snap.maxHy = static_cast<int16_t>(std::min<int>(kFieldHMax - 1, maxHy));

    for (uint16_t i = 0; i < kNumEmbers; ++i) {
        const EmberSim& e = embers_[i];
        if (e.life > 0.05f) {
            snap.embers[i] = RenderEmber{
                static_cast<int16_t>(e.x),
                static_cast<int16_t>(e.y),
                clampU8(static_cast<int>(100.0f + e.life * 155.0f)),
                (e.life > 0.55f) ? static_cast<uint8_t>(2) : static_cast<uint8_t>(1),
            };
        } else {
            snap.embers[i].heat = 0;
        }
    }

    snapshots_.publish();
}

void FireEffect::beginFrame() {
    snapshots_.acquire();
    const uint8_t palIdx = snapshots_.front().paletteIdx;
    if (palIdx != cachedPaletteIdx_) {
        rebuildPaletteLut(palIdx);
    }
}

void FireEffect::render(board::StripBuffer& strip) {
    // Pure black AMOLED background
    std::memset(strip.pixels, 0,
                static_cast<size_t>(strip.width) * strip.height * sizeof(uint16_t));

    const Snapshot& snap = snapshots_.front();
    const uint16_t* __restrict lut = colorLut_.data();

    const int y0 = static_cast<int>(strip.yStart);
    const int hy0 = y0 >> 1;
    const int hHeight = static_cast<int>(strip.height) >> 1;
    const int hy1 = hy0 + hHeight;

    // 1. Accumulate multi-size metaball flame puffs into L1-cached strip heat field
    if (hy1 > snap.minHy && hy0 <= snap.maxHy) {
        std::memset(heatField_.data(), 0,
                    static_cast<size_t>(hHeight) * kFieldW * sizeof(uint16_t));

        for (uint16_t i = 0; i < kNumPuffs; ++i) {
            const RenderPuff& p = snap.puffs[i];
            if (p.heat < 8) {
                continue;
            }
            const SplatKernel& sk = kernels_[p.sizeIdx];
            const int r = sk.radius;
            const int pyTop = static_cast<int>(p.hy) - r;
            const int pyBot = static_cast<int>(p.hy) + r;
            if (pyBot < hy0 || pyTop >= hy1) {
                continue;
            }

            const int clipY0 = std::max(hy0, pyTop);
            const int clipY1 = std::min(hy1 - 1, pyBot);
            const int px = static_cast<int>(p.hx);
            const uint32_t pHeat = p.heat;

            for (int sy = clipY0; sy <= clipY1; ++sy) {
                const int ky = sy - pyTop;
                const int x0 = std::max(0, px + sk.spanMin[ky]);
                const int x1 = std::min(kFieldW - 1, px + sk.spanMax[ky]);
                if (x0 > x1) {
                    continue;
                }
                const uint8_t* __restrict kRow =
                    sk.weights.data() + static_cast<size_t>(ky * sk.size + (x0 - (px - r)));
                uint16_t* __restrict hRow =
                    heatField_.data() + static_cast<size_t>(sy - hy0) * kFieldW + x0;
                const int len = x1 - x0 + 1;

                for (int k = 0; k < len; ++k) {
                    hRow[k] = static_cast<uint16_t>(hRow[k] + ((kRow[k] * pHeat * 3U) >> 10));
                }
            }
        }

        // 2. Blackbody LUT lookup + 32-bit aligned 2x2 blit (zero PSRAM, zero rotation overhead!)
        for (int hr = 0; hr < hHeight; ++hr) {
            const int hy = hy0 + hr;
            const int xMin = halfXMin_[hy];
            const int xMax = halfXMax_[hy];
            if (xMin > xMax) {
                continue;
            }
            const uint16_t* __restrict hCur =
                heatField_.data() + static_cast<size_t>(hr) * kFieldW;
            uint32_t* __restrict outRow0 = reinterpret_cast<uint32_t*>(
                strip.pixels + static_cast<size_t>(hr * 2) * strip.width);
            uint32_t* __restrict outRow1 = reinterpret_cast<uint32_t*>(
                strip.pixels + static_cast<size_t>(hr * 2 + 1) * strip.width);

            for (int hx = xMin; hx <= xMax; ++hx) {
                uint16_t h = hCur[hx];
                if (h <= 34U) {
                    continue;  // Pure #000000 AMOLED black
                }
                if (h > 255U) {
                    h = 255U;
                }
                const uint16_t c = lut[h];
                const uint32_t pair = (static_cast<uint32_t>(c) << 16) | c;
                outRow0[hx] = pair;
                outRow1[hx] = pair;
            }
        }
    }

    // 3. Overlay crisp full-resolution rising glowing embers
    const int y1 = y0 + static_cast<int>(strip.height);
    for (const RenderEmber& e : snap.embers) {
        if (e.heat < 35) {
            continue;
        }
        const int r = static_cast<int>(e.radius);
        const int py = static_cast<int>(e.py);
        if (py + r < y0 || py - r >= y1) {
            continue;
        }
        const uint16_t col = lut[e.heat];
        const int px = static_cast<int>(e.px);
        const int sy0 = std::max(y0, py - r);
        const int sy1 = std::min(y1 - 1, py + r);
        const int sx0 = std::max(0, px - r);
        const int sx1 = std::min<int>(strip.width - 1, px + r);
        for (int sy = sy0; sy <= sy1; ++sy) {
            const int dy = sy - py;
            uint16_t* line = strip.pixels + static_cast<size_t>(sy - y0) * strip.width;
            for (int sx = sx0; sx <= sx1; ++sx) {
                const int dx = sx - px;
                if (dx * dx + dy * dy <= r * r + 1) {
                    line[sx] = col;
                }
            }
        }
    }
}

}  // namespace effects
