#pragma once

#include <array>
#include <cstdint>
#include "board/board_config.hpp"
#include "core/effect.hpp"
#include "core/triple_buffer.hpp"

namespace effects {

// Procedural Domain-Warped 3-Octave FBM Noise Flame ("Shader Flame") for Round 466x466 AMOLED.
// - Core 1 (~125 Hz): Smoothly tracks true-vertical IMU gravity vector, walk/shake stoking,
//   touch heat flare, and scrolling noise phase.
// - Core 0 (~55-65 FPS): Fixed-point UV stepping across a 4 KB L1-cached tileable noise table
//   at half resolution (233x233 -> 32-bit aligned 2x2 blit) on pure #000000 AMOLED background.
class ShaderFlameEffect final : public core::Effect {
public:
    const char* name() const override { return "Shader Flame"; }

    void init(const core::CircleGeometry& geom) override;
    void onActivate() override;
    void onAction(core::EffectAction action) override;

    void update(float dt, const board::ImuData& imu,
                const board::TouchSnapshot& touch) override;
    void beginFrame() override;
    void render(board::StripBuffer& strip) override;

private:
    static constexpr int kFieldW = board::kDisplayWidth / 2;      // 233
    static constexpr int kFieldHMax = board::kDisplayHeight / 2;  // 233
    static constexpr int kNoiseSize = 64;                         // 64x64 = 4 KB in L1 cache
    static constexpr int kNoiseMask = kNoiseSize - 1;

    struct Snapshot {
        float upX = 1.0f;         // True-vertical "UP" unit vector in native panel coords
        float upY = 0.0f;
        float scrollT = 0.0f;     // Continuous upward flame scroll time
        float stoke = 0.0f;       // 0..1 extra flame height & intensity
        bool touchActive = false;
        int16_t touchHx = 116;    // Half-res native touch coordinates
        int16_t touchHy = 116;
        uint8_t paletteIdx = 0;
    };

    void buildStaticLuts();
    void rebuildPaletteLut(uint8_t paletteIdx);

    core::CircleGeometry geom_{};
    core::TripleBuffer<Snapshot> snapshots_{};

    // Core 1 state
    float upX_ = 1.0f;
    float upY_ = 0.0f;
    float scrollT_ = 0.0f;
    float stoke_ = 0.0f;
    bool imuInit_ = false;
    float prevAx_ = 0.0f;
    float prevAy_ = 0.0f;
    float prevAz_ = 0.0f;
    uint8_t paletteIdx_ = 0;

    // Core 0 precomputed L1-resident LUTs (zero PSRAM framebuffer)
    std::array<uint8_t, kNoiseSize * kNoiseSize> noiseTex_{};
    std::array<uint16_t, 256> invConeLut_{};
    std::array<int16_t, kFieldHMax> halfXMin_{};
    std::array<int16_t, kFieldHMax> halfXMax_{};

    uint8_t cachedPaletteIdx_ = 0xFF;
    std::array<uint16_t, 256> colorLut_{};
};

}  // namespace effects
