#include "effects/eye_effect.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace effects {

namespace {

constexpr float kPi = 3.14159265f;
constexpr float kTwoPi = 6.2831853f;

struct EyePreset {
    const char* label;
    bool slitPupil;
    bool pureBlackSclera;
    bool cyberPattern;
    // Sclera center & outer rim vignette colors
    uint8_t scleraCenterR, scleraCenterG, scleraCenterB;
    uint8_t scleraEdgeR, scleraEdgeG, scleraEdgeB;
    // Iris outer limbal -> mid stroma -> bright fibers -> inner collarette ring
    uint8_t limbalR, limbalG, limbalB;
    uint8_t baseR, baseG, baseB;
    uint8_t fiberR, fiberG, fiberB;
    uint8_t collarR, collarG, collarB;
};

constexpr EyePreset kPresets[] = {
    // 0: Ocean Human — realistic veined sclera + rich sapphire/amber fibrous iris
    {
        "Ocean Human", false, false, false,
        244, 240, 234,   148, 128, 126,
        10, 24, 42,      18, 92, 152,
        78, 198, 244,    198, 148, 66,
    },
    // 1: Dragon Amber — fiery molten gold fibrous iris + vertical slit + dark smoky sclera
    {
        "Dragon Amber", true, false, false,
        54, 42, 30,      14, 10, 8,
        42, 10, 2,       210, 82, 8,
        255, 196, 36,    255, 236, 130,
    },
    // 2: Cat Emerald — vivid jade striated iris + feline slit + warm pale sclera
    {
        "Cat Emerald", true, false, false,
        228, 224, 206,   122, 114, 96,
        8, 36, 20,       20, 148, 72,
        118, 250, 156,   236, 224, 94,
    },
    // 3: Cyber Cyan — glowing sci-fi concentric tech iris on pure #000000 AMOLED sclera
    {
        "Cyber Cyan", false, true, true,
        0, 0, 0,         0, 0, 0,
        8, 48, 72,       14, 156, 218,
        140, 248, 255,   220, 255, 255,
    },
    // 4: Crimson Void — deep glowing crimson iris on obsidian sclera
    {
        "Crimson Void", false, false, false,
        36, 16, 18,      8, 2, 4,
        32, 4, 8,        156, 14, 24,
        255, 64, 58,     255, 184, 120,
    },
};

constexpr size_t kNumPresets = sizeof(kPresets) / sizeof(kPresets[0]);

inline uint8_t clampU8(int v) noexcept {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return static_cast<uint8_t>(v);
}

// Convert native touch coordinates (nx, ny) -> wearer coordinates (wx, wy)
inline void nativeToWearer(int nx, int ny, int& wx, int& wy) noexcept {
#if defined(CONFIG_BOARD_ORIENT_USB_UP)
    wx = (board::kDisplayHeight - 1) - ny;
    wy = nx;
#elif defined(CONFIG_BOARD_ORIENT_USB_DOWN)
    wx = ny;
    wy = (board::kDisplayWidth - 1) - nx;
#elif defined(CONFIG_BOARD_ORIENT_USB_RIGHT)
    wx = (board::kDisplayWidth - 1) - nx;
    wy = (board::kDisplayHeight - 1) - ny;
#else  // CONFIG_BOARD_ORIENT_USB_LEFT
    wx = nx;
    wy = ny;
#endif
}

inline uint16_t darkenRgb565Be(uint16_t cBe, int scale8) noexcept {
    const uint16_t c = board::rgb565Swap(cBe);
    const int r = (((c >> 11) & 0x1F) * scale8) >> 8;
    const int g = (((c >> 5) & 0x3F) * scale8) >> 8;
    const int b = ((c & 0x1F) * scale8) >> 8;
    return board::rgb565Swap(static_cast<uint16_t>((r << 11) | (g << 5) | b));
}

}  // namespace

float EyeEffect::nextRand01() {
    // Fast xorshift32 PRNG
    uint32_t x = rngState_;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rngState_ = x;
    return static_cast<float>(x & 0x00FFFFFFU) / static_cast<float>(0x01000000U);
}

void EyeEffect::init(const core::CircleGeometry& geom) {
    geom_ = geom;
    buildStaticLuts();
    rebuildPresetLuts(presetIdx_);

    Snapshot initial;
    initial.presetIdx = presetIdx_;
    snapshots_.reset(initial);
}

void EyeEffect::buildStaticLuts() {
    // 1. Precompute half-res polar LUT for iris circle (zero sqrt/atan2 in Core 0 render loop!)
    const float maxR = static_cast<float>(kPolarHalf);
    for (int uy = 0; uy < kPolarSize; ++uy) {
        const float dy = static_cast<float>(uy - kPolarHalf);
        for (int ux = 0; ux < kPolarSize; ++ux) {
            const float dx = static_cast<float>(ux - kPolarHalf);
            const float r = std::sqrt(dx * dx + dy * dy);
            uint16_t packed = 0xFFFFU;
            if (r <= maxR) {
                float ang = std::atan2(dy, dx);
                if (ang < 0.0f) {
                    ang += kTwoPi;
                }
                const int angIdx = static_cast<int>(ang * (static_cast<float>(kIrisAngles) / kTwoPi)) &
                                   (kIrisAngles - 1);
                const int rad7 = std::clamp(static_cast<int>((r / maxR) * 127.0f + 0.5f), 0, 127);
                packed = static_cast<uint16_t>((angIdx << 8) | rad7);
            }
            polarLut_[static_cast<size_t>(uy * kPolarSize + ux)] = packed;
        }
    }

    // 2. Precompute per-column circular screen bounds in wearer coordinates
    const int cx = static_cast<int>(geom_.cx);
    const int cy = static_cast<int>(geom_.cy);
    const int rad = static_cast<int>(geom_.radius) - 1;
    const int rad2 = rad * rad;
    for (int wx = 0; wx < board::kDisplayWidth; ++wx) {
        const int dx = wx - cx;
        const int dx2 = dx * dx;
        if (dx2 > rad2) {
            circleYMin_[wx] = 1;
            circleYMax_[wx] = 0;
        } else {
            const int span = static_cast<int>(std::sqrt(static_cast<float>(rad2 - dx2)));
            circleYMin_[wx] = static_cast<int16_t>(std::max(0, cy - span));
            circleYMax_[wx] = static_cast<int16_t>(std::min<int>(board::kDisplayHeight - 1, cy + span));
        }
    }
}

void EyeEffect::rebuildPresetLuts(uint8_t presetIdx) {
    const EyePreset& p = kPresets[presetIdx % kNumPresets];
    cachedPresetIdx_ = presetIdx;
    isSlitPupil_ = p.slitPupil;
    pureBlackSclera_ = p.pureBlackSclera;

    // 1. Spherical sclera shading LUT indexed by r^2 >> 9 (0..127 -> center to bezel edge)
    for (int i = 0; i < 128; ++i) {
        if (p.pureBlackSclera) {
            scleraShadeLut_[i] = board::kColorBlack;
            scleraShadowLut_[i] = board::kColorBlack;
            continue;
        }
        // rNorm2 in [0..1] across eyeball radius (~232 px -> r2_max ≈ 53824 -> >>9 = 105)
        const float rNorm2 = std::min(1.0f, static_cast<float>(i) / 106.0f);
        // Smooth cosine-sphere lighting + subtle outer corner warmth/vignette
        const float sphere = std::sqrt(std::max(0.0f, 1.0f - rNorm2 * 0.88f));
        const float edgeT = 1.0f - sphere;
        const int r = static_cast<int>(p.scleraCenterR + (p.scleraEdgeR - p.scleraCenterR) * edgeT);
        const int g = static_cast<int>(p.scleraCenterG + (p.scleraEdgeG - p.scleraCenterG) * edgeT);
        const int b = static_cast<int>(p.scleraCenterB + (p.scleraEdgeB - p.scleraCenterB) * edgeT);
        scleraShadeLut_[i] = board::rgb565Be(clampU8(r), clampU8(g), clampU8(b));
        scleraShadowLut_[i] = board::rgb565Be(
            clampU8((r * 150) >> 8), clampU8((g * 145) >> 8), clampU8((b * 155) >> 8));
    }

    // 2. Procedural fibrous polar iris texture (128 angles x 64 radial steps)
    for (int a = 0; a < kIrisAngles; ++a) {
        const float theta = static_cast<float>(a) * (kTwoPi / static_cast<float>(kIrisAngles));
        // Deterministic per-angle fiber seed (gives fine crisp radial strands!)
        uint32_t h = static_cast<uint32_t>(a * 2654435761U) ^ (static_cast<uint32_t>(presetIdx) * 0x9E3779B9U);
        h ^= h >> 16;
        const float fineNoise = static_cast<float>(h & 0xFFU) / 255.0f;

        // Multi-harmonic organic stroma strands
        const float wave =
            0.42f * std::sin(theta * 13.0f + 0.7f) +
            0.33f * std::sin(theta * 29.0f + 2.1f) +
            0.25f * std::sin(theta * 53.0f + 4.3f);
        const float fiberStrength = std::clamp(0.45f + 0.35f * wave + 0.35f * (fineNoise - 0.5f), 0.0f, 1.0f);

        // Wavy collarette boundary near inner 30% of iris
        const float collarR = 0.28f + 0.06f * std::sin(theta * 9.0f + 1.2f) + 0.03f * std::cos(theta * 17.0f);

        for (int ri = 0; ri < kIrisRadii; ++ri) {
            const float rn = static_cast<float>(ri) / static_cast<float>(kIrisRadii - 1);  // 0 (pupil) -> 1 (rim)

            float r, g, b;
            if (p.cyberPattern) {
                // Sleek glowing sci-fi concentric tech arcs + fine radial ticks
                const bool outerRing = (rn > 0.88f && rn < 0.97f);
                const bool midArc = (rn > 0.52f && rn < 0.62f) && ((a & 15) < 11);
                const bool innerRing = (rn > 0.04f && rn < 0.14f);
                const bool tick = ((a & 7) == 0) && (rn > 0.22f && rn < 0.82f);
                const float baseGlow = 0.28f + 0.35f * fiberStrength * (1.0f - std::fabs(rn - 0.48f));
                float boost = baseGlow;
                if (outerRing) boost = 0.92f;
                else if (innerRing) boost = 1.0f;
                else if (midArc) boost = 0.78f;
                else if (tick) boost = 0.68f;

                r = p.limbalR + (p.fiberR - p.limbalR) * boost;
                g = p.limbalG + (p.fiberG - p.limbalG) * boost;
                b = p.limbalB + (p.fiberB - p.limbalB) * boost;
                if (innerRing || outerRing) {
                    r += (p.collarR - r) * 0.45f;
                    g += (p.collarG - g) * 0.45f;
                    b += (p.collarB - b) * 0.45f;
                }
            } else {
                // Organic fibrous iris: base stroma + bright radial fibers + wavy collarette + dark limbal ring
                // Radial undulation breaks up straight lines into feathery natural iris crypts
                const float crypt = 0.82f + 0.18f * std::sin(rn * 18.0f + theta * 5.0f);
                const float fMix = fiberStrength * crypt;

                r = p.baseR + (p.fiberR - p.baseR) * fMix;
                g = p.baseG + (p.fiberG - p.baseG) * fMix;
                b = p.baseB + (p.fiberB - p.baseB) * fMix;

                // Inner golden/contrasting collarette glow
                const float distCollar = std::fabs(rn - collarR);
                if (distCollar < 0.18f) {
                    const float cT = (1.0f - distCollar / 0.18f);
                    const float cMix = cT * cT * (0.45f + 0.45f * fiberStrength);
                    r += (p.collarR - r) * cMix;
                    g += (p.collarG - g) * cMix;
                    b += (p.collarB - b) * cMix;
                }

                // Slight deepening right around the pupil edge
                if (rn < 0.09f) {
                    const float pDark = 0.55f + 0.45f * (rn / 0.09f);
                    r *= pDark;
                    g *= pDark;
                    b *= pDark;
                }

                // Outer dark limbal ring (smooth transition into sclera)
                if (rn > 0.80f) {
                    const float limT = (rn - 0.80f) / 0.20f;
                    const float limMix = limT * limT;
                    r += (p.limbalR - r) * limMix;
                    g += (p.limbalG - g) * limMix;
                    b += (p.limbalB - b) * limMix;
                }
            }

            irisTex_[static_cast<size_t>(a * kIrisRadii + ri)] =
                board::rgb565Be(clampU8(static_cast<int>(r)),
                                clampU8(static_cast<int>(g)),
                                clampU8(static_cast<int>(b)));
        }
    }
}

void EyeEffect::onActivate() {
    // Welcoming blink & center glance when swiping to the Eye
    blinking_ = true;
    blinkPhase_ = 0.0f;
    targetGazeX_ = 0.0f;
    targetGazeY_ = 0.0f;
    startGazeX_ = gazeX_;
    startGazeY_ = gazeY_;
    saccadeT_ = 0.0f;
    saccadeDur_ = 0.14f;
    holdTimer_ = 1.0f;
}

void EyeEffect::onAction(core::EffectAction action) {
    if (action == core::EffectAction::CycleVariant) {
        presetIdx_ = static_cast<uint8_t>((presetIdx_ + 1) % kNumPresets);
        // Blink cleanly across preset switch!
        blinking_ = true;
        blinkPhase_ = 0.0f;
        targetPupilScale_ = 0.46f;
    }
}

void EyeEffect::update(float dt, const board::ImuData& imu,
                       const board::TouchSnapshot& touch) {
    dt = std::clamp(dt, 0.002f, 0.05f);
    time_ += dt;
    if (startleCooldown_ > 0.0f) {
        startleCooldown_ = std::max(0.0f, startleCooldown_ - dt);
    }

    // 1. IMU motion/shake awareness (startled glance + pupil dilation!)
    if (imu.valid) {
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
            if (jerk > 0.65f && startleCooldown_ <= 0.0f) {
                // Startled glance in the direction of motion + widen eye + dilate pupil
                widenVal_ = std::min(1.0f, widenVal_ + 0.85f);
                targetPupilScale_ = 0.56f;
                pupilTimer_ = 1.2f;
                startleCooldown_ = 0.55f;

                int wxDir = 0, wyDir = 0;
                nativeToWearer(static_cast<int>(233.0f + dAx * 100.0f),
                               static_cast<int>(233.0f + dAy * 100.0f), wxDir, wyDir);
                startGazeX_ = gazeX_;
                startGazeY_ = gazeY_;
                targetGazeX_ = std::clamp(static_cast<float>(wxDir - 233) * 0.9f, -68.0f, 68.0f);
                targetGazeY_ = std::clamp(static_cast<float>(wyDir - 233) * 0.7f, -46.0f, 46.0f);
                saccadeT_ = 0.0f;
                saccadeDur_ = 0.08f;
                holdTimer_ = 0.9f;
            }
        }
    }

    // Decay startled eye widening smoothly back to relaxed state
    widenVal_ *= std::exp(-2.4f * dt);

    // 2. Touch finger tracking + tap blink/flinch
    if (touch.pressed) {
        int wx = 233, wy = 233;
        nativeToWearer(touch.x, touch.y, wx, wy);
        const float tx = std::clamp((static_cast<float>(wx) - 233.0f) * 0.52f, -74.0f, 74.0f);
        const float ty = std::clamp((static_cast<float>(wy) - 233.0f) * 0.44f, -54.0f, 54.0f);

        // Smooth responsive spring-like tracking toward fingertip
        const float follow = 1.0f - std::exp(-18.0f * dt);
        gazeX_ += (tx - gazeX_) * follow;
        gazeY_ += (ty - gazeY_) * follow;
        targetGazeX_ = gazeX_;
        targetGazeY_ = gazeY_;
        saccadeT_ = 1.0f;
        holdTimer_ = 0.6f;

        if (!wasTouchPressed_) {
            // Focus curiosity dilation when finger touches screen
            targetPupilScale_ = 0.52f;
            widenVal_ = std::min(1.0f, widenVal_ + 0.35f);
        }
        wasTouchPressed_ = true;
    } else {
        wasTouchPressed_ = false;
        if (touch.gesture == board::TouchGesture::Tap) {
            // Quick startled blink + pupil dilation on tap!
            blinking_ = true;
            blinkPhase_ = 0.0f;
            widenVal_ = 0.65f;
            targetPupilScale_ = 0.56f;
        }

        // Autonomous lifelike saccades (fast dart -> calm hold with tiny micro-tremor)
        if (saccadeT_ < 1.0f) {
            saccadeT_ = std::min(1.0f, saccadeT_ + dt / saccadeDur_);
            // Cubic ease-out gives realistic crisp eyeball acceleration/deceleration
            const float inv = 1.0f - saccadeT_;
            const float ease = 1.0f - inv * inv * inv;
            gazeX_ = startGazeX_ + (targetGazeX_ - startGazeX_) * ease;
            gazeY_ = startGazeY_ + (targetGazeY_ - startGazeY_) * ease;
        } else {
            holdTimer_ -= dt;
            if (holdTimer_ <= 0.0f) {
                startGazeX_ = gazeX_;
                startGazeY_ = gazeY_;

                // Pick organic next gaze point: 35% chance to look straight ahead, 65% look around
                const float rPick = nextRand01();
                if (rPick < 0.32f) {
                    targetGazeX_ = (nextRand01() - 0.5f) * 18.0f;
                    targetGazeY_ = (nextRand01() - 0.5f) * 14.0f;
                } else {
                    const float ang = nextRand01() * kTwoPi;
                    const float dist = 24.0f + nextRand01() * 52.0f;
                    targetGazeX_ = std::cos(ang) * dist;
                    targetGazeY_ = std::sin(ang) * (dist * 0.68f);
                }

                // Distance-proportional saccade duration (~70-130 ms)
                const float d = std::hypot(targetGazeX_ - startGazeX_, targetGazeY_ - startGazeY_);
                saccadeDur_ = std::clamp(0.065f + d * 0.00075f, 0.07f, 0.14f);
                saccadeT_ = 0.0f;
                holdTimer_ = 0.65f + nextRand01() * 2.2f;
            }
        }
    }

    // 3. Autonomous organic blinking (fast close ~95ms, brief hold ~25ms, smooth open ~165ms)
    if (!blinking_) {
        blinkTimer_ -= dt;
        if (blinkTimer_ <= 0.0f) {
            blinking_ = true;
            blinkPhase_ = 0.0f;
            doubleBlinkQueued_ = (nextRand01() < 0.16f);
        }
    }
    if (blinking_) {
        blinkPhase_ += dt;
        constexpr float kCloseDur = 0.095f;
        constexpr float kShutDur = 0.028f;
        constexpr float kOpenDur = 0.165f;
        if (blinkPhase_ < kCloseDur) {
            const float t = blinkPhase_ / kCloseDur;
            blinkVal_ = t * t;  // Accelerating snap shut
        } else if (blinkPhase_ < kCloseDur + kShutDur) {
            blinkVal_ = 1.0f;
        } else if (blinkPhase_ < kCloseDur + kShutDur + kOpenDur) {
            const float t = (blinkPhase_ - kCloseDur - kShutDur) / kOpenDur;
            const float inv = 1.0f - t;
            blinkVal_ = inv * inv;  // Smooth gentle lid lift
        } else {
            blinkVal_ = 0.0f;
            blinking_ = false;
            if (doubleBlinkQueued_) {
                doubleBlinkQueued_ = false;
                blinkTimer_ = 0.14f;
            } else {
                blinkTimer_ = 2.2f + nextRand01() * 4.2f;
            }
        }
    }

    // 4. Dynamic pupil breathing + random accommodation
    pupilTimer_ -= dt;
    if (pupilTimer_ <= 0.0f) {
        targetPupilScale_ = 0.28f + nextRand01() * 0.24f;
        pupilTimer_ = 1.6f + nextRand01() * 2.8f;
    }
    const float breath = 0.022f * std::sin(time_ * 1.9f);
    pupilScale_ += ((targetPupilScale_ + breath) - pupilScale_) * (1.0f - std::exp(-4.5f * dt));
    pupilScale_ = std::clamp(pupilScale_, 0.22f, 0.62f);

    // Subtle biological micro-tremor so the gaze never looks frozen
    const float microX = 1.2f * std::sin(time_ * 2.7f) + 0.6f * std::cos(time_ * 6.1f);
    const float microY = 0.9f * std::cos(time_ * 3.3f);

    Snapshot& out = snapshots_.back();
    out.gazeX = gazeX_ + microX;
    out.gazeY = gazeY_ + microY;
    out.blink = blinkVal_;
    out.widen = widenVal_;
    out.pupilScale = pupilScale_;
    out.presetIdx = presetIdx_;
    snapshots_.publish();
}

void EyeEffect::beginFrame() {
    snapshots_.acquire();
    const Snapshot& s = snapshots_.front();

    if (s.presetIdx != cachedPresetIdx_) {
        rebuildPresetLuts(s.presetIdx);
    }

    irisCx_ = static_cast<int>(geom_.cx) + static_cast<int>(s.gazeX + 0.5f);
    irisCy_ = static_cast<int>(geom_.cy) + static_cast<int>(s.gazeY + 0.5f);

    // Precompute round pupil radial remap LUT (zero division per pixel in render!)
    const int pupilRad7 = std::clamp(static_cast<int>(s.pupilScale * 127.0f), 20, 86);
    const int irisSpan = std::max(1, 127 - pupilRad7);
    for (int r = 0; r < 128; ++r) {
        if (r < pupilRad7) {
            radialRemap_[r] = 0xFFU;  // Inside round pupil
        } else {
            const int mapped = ((r - pupilRad7) * (kIrisRadii - 1)) / irisSpan;
            radialRemap_[r] = static_cast<uint8_t>(std::clamp(mapped, 0, kIrisRadii - 1));
        }
    }

    // Vertical slit pupil dimensions for Dragon/Cat presets
    slitHalfW_ = std::clamp(static_cast<int>(s.pupilScale * 95.0f - 12.0f), 7, 54);
    slitHalfH_ = std::clamp(static_cast<int>(76.0f + s.pupilScale * 38.0f), 78, 102);

    // Fixed room-light wet corneal catchlights (slight parallax shift with iris for 3D cornea)
    glint1X_ = 194 + static_cast<int>(s.gazeX * 0.25f);
    glint1Y_ = 188 + static_cast<int>(s.gazeY * 0.25f);
    glint2X_ = 266 + static_cast<int>(s.gazeX * 0.20f);
    glint2Y_ = 266 + static_cast<int>(s.gazeY * 0.20f);

    // Precompute anatomical curved upper & lower eyelid curves across wx [0..465]
    // Upper lid tracks vertical gaze slightly (classic Uncanny Eyes lifelike cue!)
    const float gazeTrack = s.gazeY * 0.42f;
    const float wideLift = s.widen * 34.0f;
    const float baseUpperTop = 44.0f + gazeTrack - wideLift;   // Higher = more open
    const float baseLowerBot = 424.0f + gazeTrack * 0.18f + wideLift * 0.45f;
    const float closeSeamY = 258.0f + gazeTrack * 0.35f;       // Realistic lower-center blink seam

    const float openUpperPeak = std::clamp(baseUpperTop, 8.0f, 185.0f);
    const float openLowerPeak = std::clamp(baseLowerBot, 310.0f, 458.0f);

    const float curUpperCenter = openUpperPeak + (closeSeamY - openUpperPeak) * s.blink;
    const float curLowerCenter = openLowerPeak + (closeSeamY - openLowerPeak) * s.blink;

    const float invHalfW = 1.0f / 233.0f;
    for (int wx = 0; wx < board::kDisplayWidth; ++wx) {
        const float xn = (static_cast<float>(wx) - 233.0f) * invHalfW;  // [-1, +1]
        const float arch = std::max(0.0f, 1.0f - xn * xn);              // Smooth almond arch
        // Slightly sharper curve near corners
        const float archCurve = std::sqrt(arch);

        const float uy = closeSeamY - (closeSeamY - curUpperCenter) * archCurve;
        const float ly = closeSeamY + (curLowerCenter - closeSeamY) * archCurve;

        int16_t uInt = static_cast<int16_t>(uy);
        int16_t lInt = static_cast<int16_t>(ly);

        // Intersect with physical round display circle
        if (uInt < circleYMin_[wx]) uInt = circleYMin_[wx];
        if (lInt > circleYMax_[wx]) lInt = circleYMax_[wx];

        upperLidY_[wx] = uInt;
        lowerLidY_[wx] = lInt;
    }
}

void EyeEffect::render(board::StripBuffer& strip) {
    // Pure black background — blinking eyelids & bezel draw zero AMOLED power!
    std::memset(strip.pixels, 0,
                static_cast<size_t>(strip.width) * strip.height * sizeof(uint16_t));

    const uint16_t* __restrict polarLut = polarLut_.data();
    const uint16_t* __restrict irisTex = irisTex_.data();
    const uint16_t* __restrict scleraLut = scleraShadeLut_.data();
    const uint16_t* __restrict scleraShadowLut = scleraShadowLut_.data();
    const uint8_t* __restrict radRemap = radialRemap_.data();

    const int iCx = irisCx_;
    const int iCy = irisCy_;
    const bool slit = isSlitPupil_;
    const bool blackSclera = pureBlackSclera_;
    const int slitW = slitHalfW_;
    const int slitH = slitHalfH_;
    const int slitH2 = slitH * slitH;
    const int g1x = glint1X_;
    const int g1y = glint1Y_;
    const int g2x = glint2X_;
    const int g2y = glint2Y_;
    const uint16_t glintWhite = board::rgb565Be(252, 254, 255);
    const uint16_t glintSoft = board::rgb565Be(175, 200, 215);

    auto shadeWearerPixel = [&](int wx, int wy, int upY) -> uint16_t {
        // 1. Fixed wet corneal catchlights (on top of iris & pupil for instant 3D realism)
        const int dg1x = wx - g1x;
        const int dg1y = wy - g1y;
        const int g1d2 = dg1x * dg1x + dg1y * dg1y;
        if (g1d2 < 340) {
            return (g1d2 < 210) ? glintWhite : glintSoft;
        }
        const int dg2x = wx - g2x;
        const int dg2y = wy - g2y;
        if (dg2x * dg2x + dg2y * dg2y < 42) {
            return glintSoft;
        }

        // 2. Iris & pupil region check
        const int idx = wx - iCx;
        const int idy = wy - iCy;
        const int lidDist = wy - upY;
        const bool inUpperShadow = (lidDist < 18);

        if (idx >= -kIrisRadius && idx <= kIrisRadius &&
            idy >= -kIrisRadius && idy <= kIrisRadius) {
            const int ux = (idx >> 1) + kPolarHalf;
            const int uy = (idy >> 1) + kPolarHalf;
            const uint16_t pr = polarLut[uy * kPolarSize + ux];
            if (pr != 0xFFFFU) {
                const int angIdx = pr >> 8;
                const int rawR = pr & 0x7FU;

                if (slit) {
                    // Pointed almond vertical slit pupil (Dragon / Cat)
                    const int ady = (idy < 0) ? -idy : idy;
                    if (ady < slitH) {
                        const int adx = (idx < 0) ? -idx : idx;
                        // Parabolic vertical taper: wide at center, razor-sharp at top/bottom tips
                        const int halfAtY = (slitW * (slitH2 - ady * ady)) / slitH2;
                        if (adx <= halfAtY) {
                            return board::kColorBlack;
                        }
                    }
                    // Map radial distance smoothly from slit edge -> limbal rim
                    const int rTex = std::clamp(rawR >> 1, 0, kIrisRadii - 1);
                    uint16_t col = irisTex[(angIdx << 6) | rTex];
                    if (inUpperShadow) {
                        col = darkenRgb565Be(col, 118 + lidDist * 7);
                    }
                    return col;
                } else {
                    // Round dilating pupil (Ocean Human, Cyber Cyan, Crimson Void)
                    const uint8_t rTex = radRemap[rawR];
                    if (rTex == 0xFFU) {
                        return board::kColorBlack;
                    }
                    uint16_t col = irisTex[(angIdx << 6) | rTex];
                    if (inUpperShadow) {
                        col = darkenRgb565Be(col, 118 + lidDist * 7);
                    }
                    return col;
                }
            }
        }

        // 3. Spherical sclera with subtle upper-eyelid cast shadow
        if (blackSclera) {
            return board::kColorBlack;
        }
        const int sdx = wx - 233;
        const int sdy = wy - 233;
        int lutIdx = (sdx * sdx + sdy * sdy) >> 9;
        if (lutIdx > 127) lutIdx = 127;
        return inUpperShadow ? scleraShadowLut[lutIdx] : scleraLut[lutIdx];
    };

#if defined(CONFIG_BOARD_ORIENT_USB_DOWN)
    // Fast path for USB Down (default): each native row `row` has constant wx = yStart + row,
    // and nx runs linearly along wy = 465 - nx — clip directly to [upperLidY, lowerLidY]!
    for (uint16_t row = 0; row < strip.height; ++row) {
        const int wx = static_cast<int>(strip.yStart + row);
        const int upY = upperLidY_[wx];
        const int loY = lowerLidY_[wx];
        if (upY > loY) {
            continue;  // Eyelid completely closed on this column -> stays pure #000000 black!
        }

        uint16_t* __restrict outLine = strip.pixels + static_cast<size_t>(row) * strip.width;
        const int nxStart = (board::kDisplayWidth - 1) - loY;
        const int nxEnd = (board::kDisplayWidth - 1) - upY;
        for (int nx = nxStart; nx <= nxEnd; ++nx) {
            const int wy = (board::kDisplayWidth - 1) - nx;
            outLine[nx] = shadeWearerPixel(wx, wy, upY);
        }
    }
#elif defined(CONFIG_BOARD_ORIENT_USB_UP)
    // Fast path for USB Up: constant wx = 465 - (yStart + row), wy = nx
    for (uint16_t row = 0; row < strip.height; ++row) {
        const int wx = (board::kDisplayHeight - 1) - static_cast<int>(strip.yStart + row);
        const int upY = upperLidY_[wx];
        const int loY = lowerLidY_[wx];
        if (upY > loY) {
            continue;
        }
        uint16_t* __restrict outLine = strip.pixels + static_cast<size_t>(row) * strip.width;
        for (int wy = upY; wy <= loY; ++wy) {
            outLine[wy] = shadeWearerPixel(wx, wy, upY);
        }
    }
#elif defined(CONFIG_BOARD_ORIENT_USB_RIGHT)
    for (uint16_t row = 0; row < strip.height; ++row) {
        const int wy = (board::kDisplayHeight - 1) - static_cast<int>(strip.yStart + row);
        uint16_t* __restrict outLine = strip.pixels + static_cast<size_t>(row) * strip.width;
        for (int nx = 0; nx < strip.width; ++nx) {
            const int wx = (board::kDisplayWidth - 1) - nx;
            const int upY = upperLidY_[wx];
            if (wy >= upY && wy <= lowerLidY_[wx]) {
                outLine[nx] = shadeWearerPixel(wx, wy, upY);
            }
        }
    }
#else  // CONFIG_BOARD_ORIENT_USB_LEFT (native 0 deg)
    for (uint16_t row = 0; row < strip.height; ++row) {
        const int wy = static_cast<int>(strip.yStart + row);
        uint16_t* __restrict outLine = strip.pixels + static_cast<size_t>(row) * strip.width;
        for (int wx = 0; wx < strip.width; ++wx) {
            const int upY = upperLidY_[wx];
            if (wy >= upY && wy <= lowerLidY_[wx]) {
                outLine[wx] = shadeWearerPixel(wx, wy, upY);
            }
        }
    }
#endif
}

}  // namespace effects
