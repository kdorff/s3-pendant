#pragma once

#include <array>
#include <cstdint>
#include "board/board_config.hpp"
#include "core/effect.hpp"
#include "core/triple_buffer.hpp"

namespace effects {

// High-FPS Metaball Particle Torch ("Living Flame") for Round 466x466 AMOLED.
// - Core 1 (~125 Hz): 180 buoyant multi-size flame puffs spawning along the gravity-aligned
//   curved bottom brazier, rising strictly opposite QMI8658 gravity with analytical curl-vortex
//   turbulence, gyro Z spiral whip, walk/shake stoking, finger ignition, and 32 rising embers.
// - Core 0 (65+ FPS): Lock-free TripleBuffer snapshot -> L1-cached half-res (233x233) branchless
//   3-size metaball accumulation -> 256-entry blackbody RGB565 LUT -> 32-bit aligned 2x2 blit
//   on pure #000000 AMOLED background + crisp full-res glowing embers.
class FireEffect final : public core::Effect {
public:
    const char* name() const override { return "Living Flame"; }

    void init(const core::CircleGeometry& geom) override;
    void onActivate() override;
    void onAction(core::EffectAction action) override;

    void update(float dt, const board::ImuData& imu,
                const board::TouchSnapshot& touch) override;
    void beginFrame() override;
    void render(board::StripBuffer& strip) override;

private:
    static constexpr uint16_t kNumPuffs = 180;
    static constexpr uint16_t kNumEmbers = 32;

    // Half-resolution metaball field (233x233 -> 2x2 aligned upscale to 466x466)
    static constexpr int kFieldW = board::kDisplayWidth / 2;       // 233
    static constexpr int kFieldHMax = board::kDisplayHeight / 2;   // 233
    static constexpr int kStripHalfRows = board::kDisplayStripLines / 2;

    // 3 kernel radii in half-res px: Large roaring base (17), Mid tongue (13), Fine tip wisp (8)
    static constexpr int kMaxSplatR = 17;
    static constexpr int kRadii[3] = {17, 13, 8};

    struct SplatKernel {
        int radius = 0;
        int size = 0;
        std::array<uint8_t, (kMaxSplatR * 2 + 1) * (kMaxSplatR * 2 + 1)> weights{};
        std::array<int8_t, kMaxSplatR * 2 + 1> spanMin{};
        std::array<int8_t, kMaxSplatR * 2 + 1> spanMax{};
    };

    struct RenderPuff {
        int16_t hx = kFieldW / 2;
        int16_t hy = kFieldHMax / 2;
        uint8_t heat = 0;     // 0 = inactive, 1..255 brightness/density weight
        uint8_t sizeIdx = 0;  // 0 = large base, 1 = mid flame, 2 = fine tip wisp
    };

    struct RenderEmber {
        int16_t px = -10;     // Full-res native pixel coords [0..465]
        int16_t py = -10;
        uint8_t heat = 0;     // 0 = inactive
        uint8_t radius = 1;
    };

    struct Snapshot {
        std::array<RenderPuff, kNumPuffs> puffs{};
        std::array<RenderEmber, kNumEmbers> embers{};
        int16_t minHy = kFieldHMax;
        int16_t maxHy = 0;
        uint8_t paletteIdx = 0;
    };

    struct PuffSim {
        float x = 233.0f;     // Native pixel coords [0..465]
        float y = 233.0f;
        float vx = 0.0f;
        float vy = 0.0f;
        float life = 0.0f;    // 1.0 (fresh white-hot) -> 0.0 (vanished)
        float decay = 1.4f;   // Life drain per second
        float phase = 0.0f;   // Unique curl phase
        float heatBias = 1.0f;
    };

    struct EmberSim {
        float x = 233.0f;
        float y = 233.0f;
        float vx = 0.0f;
        float vy = 0.0f;
        float life = 0.0f;
        float phase = 0.0f;
    };

    void buildStaticLuts();
    void rebuildPaletteLut(uint8_t paletteIdx);
    void spawnPuff(PuffSim& p, float upX, float upY, bool atTouch, float tx, float ty);
    void spawnEmber(float px, float py, float upX, float upY, float boost);
    uint32_t nextRand();
    float nextRand01();

    core::CircleGeometry geom_{};
    core::TripleBuffer<Snapshot> snapshots_{};

    // Core 1 simulation state
    std::array<PuffSim, kNumPuffs> puffs_{};
    std::array<EmberSim, kNumEmbers> embers_{};
    uint32_t rng_ = 0xF1AE9123U;
    float time_ = 0.0f;
    float upX_ = 0.0f;        // Smoothed true-vertical "UP" unit vector in native panel coords
    float upY_ = -1.0f;
    float stokeEnergy_ = 0.0f;
    bool imuInit_ = false;
    float prevAx_ = 0.0f;
    float prevAy_ = 0.0f;
    float prevAz_ = 0.0f;
    bool hadTouch_ = false;
    float lastTx_ = 233.0f;
    float lastTy_ = 233.0f;
    uint8_t paletteIdx_ = 0;

    // Core 0 strip-local L1-cached metaball scratch buffer + precomputed LUTs
    std::array<uint16_t, kFieldW * kStripHalfRows> heatField_{};
    std::array<SplatKernel, 3> kernels_{};
    std::array<int16_t, kFieldHMax> halfXMin_{};
    std::array<int16_t, kFieldHMax> halfXMax_{};

    uint8_t cachedPaletteIdx_ = 0xFF;
    std::array<uint16_t, 256> colorLut_{};
};

}  // namespace effects
