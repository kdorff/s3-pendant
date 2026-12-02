#pragma once

#include <array>
#include <cstdint>
#include "board/board_config.hpp"
#include "core/effect.hpp"
#include "core/triple_buffer.hpp"

namespace effects {

// Native 466x466 Procedural Lifelike Eye for Round AMOLED Pendant.
// - Core 1 (~125 Hz): Organic saccades, micro-drift, natural blinking with upper-lid tracking,
//   dynamic pupil dilation, IMU startle/glance awareness, and finger-tracking touch gaze.
// - Core 0 (50-65+ FPS): Lock-free TripleBuffer snapshot -> zero-sqrt/zero-atan2 polar LUT
//   fibrous iris renderer, round & vertical-slit pupils, wet dual corneal catchlights,
//   soft upper-lid shadow, and pure #000000 AMOLED blinking eyelids (upright for wearing orientation).
class EyeEffect final : public core::Effect {
public:
    const char* name() const override { return "Living Eye"; }

    void init(const core::CircleGeometry& geom) override;
    void onActivate() override;
    void onAction(core::EffectAction action) override;

    void update(float dt, const board::ImuData& imu,
                const board::TouchSnapshot& touch) override;
    void beginFrame() override;
    void render(board::StripBuffer& strip) override;

private:
    // Half-res polar iris lookup table: covers dx, dy in [-114, +114] via (dx>>1, dy>>1) in [-57, +57]
    static constexpr int kIrisRadius = 114;
    static constexpr int kPolarHalf = 57;
    static constexpr int kPolarSize = kPolarHalf * 2 + 1;  // 115 -> 115*115*2B = 26.4 KB

    // Procedural polar iris texture: 128 angles x 64 radial steps = 16 KB (L1 cache resident)
    static constexpr int kIrisAngles = 128;
    static constexpr int kIrisRadii = 64;

    struct Snapshot {
        float gazeX = 0.0f;         // Wearer-frame gaze offset in px [-80..+80]
        float gazeY = 0.0f;
        float blink = 0.0f;         // 0.0 = open, 1.0 = closed
        float widen = 0.0f;         // 0.0 = normal, 1.0 = wide/startled
        float pupilScale = 0.42f;   // 0.22 (constricted) .. 0.62 (dilated)
        uint8_t presetIdx = 0;
    };

    void buildStaticLuts();
    void rebuildPresetLuts(uint8_t presetIdx);
    float nextRand01();

    core::CircleGeometry geom_{};
    core::TripleBuffer<Snapshot> snapshots_{};

    // Core 1 behavioral state machine
    uint32_t rngState_ = 0xA511E9B3U;
    float time_ = 0.0f;
    float gazeX_ = 0.0f;
    float gazeY_ = 0.0f;
    float startGazeX_ = 0.0f;
    float startGazeY_ = 0.0f;
    float targetGazeX_ = 0.0f;
    float targetGazeY_ = 0.0f;
    float saccadeT_ = 1.0f;
    float saccadeDur_ = 0.10f;
    float holdTimer_ = 1.2f;

    float blinkVal_ = 0.0f;
    float blinkTimer_ = 2.8f;
    float blinkPhase_ = 0.0f;
    bool blinking_ = false;
    bool doubleBlinkQueued_ = false;

    float widenVal_ = 0.0f;
    float pupilScale_ = 0.40f;
    float targetPupilScale_ = 0.40f;
    float pupilTimer_ = 1.5f;

    bool imuInit_ = false;
    float prevAx_ = 0.0f;
    float prevAy_ = 0.0f;
    float prevAz_ = 0.0f;
    float startleCooldown_ = 0.0f;
    bool wasTouchPressed_ = false;
    uint8_t presetIdx_ = 0;

    // Core 0 precomputed static & preset-cached LUTs (internal SRAM, zero PSRAM FB)
    // polarLut_ packs (angleIdx << 8) | radius7bit, or 0xFFFF outside iris circle
    std::array<uint16_t, kPolarSize * kPolarSize> polarLut_{};
    std::array<int16_t, board::kDisplayWidth> circleYMin_{};
    std::array<int16_t, board::kDisplayWidth> circleYMax_{};

    uint8_t cachedPresetIdx_ = 0xFF;
    bool isSlitPupil_ = false;
    bool pureBlackSclera_ = false;
    std::array<uint16_t, kIrisAngles * kIrisRadii> irisTex_{};
    std::array<uint16_t, 128> scleraShadeLut_{};
    std::array<uint16_t, 128> scleraShadowLut_{};

    // Per-frame cached geometry (rebuilt once in beginFrame())
    std::array<int16_t, board::kDisplayWidth> upperLidY_{};
    std::array<int16_t, board::kDisplayWidth> lowerLidY_{};
    std::array<uint8_t, 128> radialRemap_{};  // Maps rawR [0..127] -> irisTex radius [0..63] or 0xFF (pupil)
    int irisCx_ = 233;
    int irisCy_ = 233;
    int slitHalfW_ = 14;
    int slitHalfH_ = 88;
    int glint1X_ = 200;
    int glint1Y_ = 195;
    int glint2X_ = 264;
    int glint2Y_ = 264;
};

}  // namespace effects
