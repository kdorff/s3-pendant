#pragma once

#include <array>
#include <cstdint>
#include "board/board_config.hpp"
#include "core/effect.hpp"
#include "core/triple_buffer.hpp"

namespace effects {

// High-FPS 2.5D Circular Double-Density Relaxation Fluid Simulation (Clavet et al. 2005).
// - Core 1: 240-particle single-pass symmetric double-density solver (~100-125 Hz real-time)
//           inside a shallow cylindrical 466x466 chamber, driven by QMI8658 accel + gyro swirl.
// - Core 0: Lock-free immutable TripleBuffer snapshot -> half-res (233x233) L1-cached metaball
//           field with branchless chord-trimmed splatting, 2D specular/foam RGB565 LUT, seamless
//           1-row halo normals, 32-bit aligned 2x2 blit, and full-res 466x466 circular crystal rim.
class FluidEffect final : public core::Effect {
public:
    const char* name() const override { return "Fluid Sim"; }

    void init(const core::CircleGeometry& geom) override;
    void onActivate() override;
    void onAction(core::EffectAction action) override;

    void update(float dt, const board::ImuData& imu,
                const board::TouchSnapshot& touch) override;
    void beginFrame() override;
    void render(board::StripBuffer& strip) override;

private:
    static constexpr uint16_t kParticleCount = 240;
    static constexpr int kGridRes = 12;
    static constexpr int kGridCells = kGridRes * kGridRes;
    static constexpr size_t kMaxPairs = 3200;

    // Half-resolution metaball field (233x233 -> 2x2 aligned upscale to 466x466)
    static constexpr int kFieldW = board::kDisplayWidth / 2;       // 233
    static constexpr int kFieldHMax = board::kDisplayHeight / 2;   // 233
    static constexpr int kStripHalfRows = board::kDisplayStripLines / 2;

    // Half-res metaball kernel radius (R=11 -> 23x23, seamless liquid sheet at ~45% fill)
    static constexpr int kSplatRadius = 11;
    static constexpr int kSplatSize = kSplatRadius * 2 + 1;

    struct ActivePair {
        uint16_t i;
        uint16_t j;
        float nx;
        float ny;
        float nz;
        float omq;
    };

    struct RenderParticle {
        int16_t hx = kFieldW / 2;  // Half-res X [0..232]
        int16_t hy = kFieldHMax / 2;
        uint8_t energy = 0;        // Combined speed (foam) + front Z-depth
        uint8_t pad = 0;
    };

    struct Snapshot {
        std::array<RenderParticle, kParticleCount> particles{};
        int16_t minHy = kFieldHMax;
        int16_t maxHy = 0;
        uint8_t paletteIdx = 0;
    };

    void seedParticles();
    void buildSpatialGrid();
    void stepPhysics(float dt, const board::ImuData& imu, const board::TouchSnapshot& touch);
    void publishSnapshot();
    void buildRenderLuts();
    void rebuildPaletteLut(uint8_t paletteIdx);

    core::CircleGeometry geom_{};
    core::TripleBuffer<Snapshot> snapshots_{};

    // Core 1 simulation arrays (Structure-of-Arrays for Xtensa LX7 cache efficiency)
    std::array<float, kParticleCount> x_{};
    std::array<float, kParticleCount> y_{};
    std::array<float, kParticleCount> z_{};
    std::array<float, kParticleCount> prevX_{};
    std::array<float, kParticleCount> prevY_{};
    std::array<float, kParticleCount> prevZ_{};
    std::array<float, kParticleCount> vx_{};
    std::array<float, kParticleCount> vy_{};
    std::array<float, kParticleCount> vz_{};
    std::array<float, kParticleCount> rho_{};
    std::array<float, kParticleCount> rhoNear_{};
    std::array<float, kParticleCount> press_{};
    std::array<float, kParticleCount> pressNear_{};
    std::array<float, kParticleCount> dispX_{};
    std::array<float, kParticleCount> dispY_{};
    std::array<float, kParticleCount> dispZ_{};
    std::array<float, kParticleCount> xsphX_{};
    std::array<float, kParticleCount> xsphY_{};
    std::array<float, kParticleCount> xsphZ_{};

    // Uniform XY spatial hash grid (11x11 cells, cell size >= interaction radius)
    std::array<int16_t, kGridCells> cellHead_{};
    std::array<int16_t, kParticleCount> nextInCell_{};

    // Flat symmetric (j > i) active pair cache built once per step
    std::array<ActivePair, kMaxPairs> pairs_{};

    // IMU smoothing & touch interaction state (Core 1 only)
    bool imuFilterInit_ = false;
    float filtAx_ = 0.0f;
    float filtAy_ = 1.0f;
    float filtAz_ = 0.0f;
    float prevGzRad_ = 0.0f;
    float filteredAlphaZ_ = 0.0f;
    bool hadTouch_ = false;
    float lastTouchWx_ = 0.0f;
    float lastTouchWy_ = 0.0f;
    uint8_t paletteIdx_ = 0;

    // Core 0 strip-local L1-cache-resident metaball scratch buffers:
    // +2 halo rows (hyStart-1 and hyStart+hHeight) for seamless vertical normals across strips
    std::array<uint16_t, kFieldW * (kStripHalfRows + 2)> densityField_{};
    std::array<uint16_t, kFieldW * kStripHalfRows> energyField_{};

    // Precomputed radial metaball kernel + exact per-row non-zero spans (branchless splat)
    std::array<uint8_t, kSplatSize * kSplatSize> splatKernel_{};
    std::array<int8_t, kSplatSize> kernelSpanMin_{};
    std::array<int8_t, kSplatSize> kernelSpanMax_{};

    // Active palette 2D RGB565 shading LUT (1 KB -> 100% L1 cache resident)
    uint8_t cachedPaletteIdx_ = 0xFF;
    uint16_t rimColorBe_ = 0;
    std::array<uint16_t, 16 * 32> shadeLut_{};
    std::array<uint16_t, 16> edgeLut_{};

    // Per-row circular bounds (half-res for metaball clip, full-res for crisp crystal rim)
    std::array<int16_t, kFieldHMax> halfXMin_{};
    std::array<int16_t, kFieldHMax> halfXMax_{};
    std::array<int16_t, board::kDisplayHeight> fullXMin_{};
    std::array<int16_t, board::kDisplayHeight> fullXMax_{};
    std::array<int16_t, board::kDisplayHeight> rimInnerMin_{};
    std::array<int16_t, board::kDisplayHeight> rimInnerMax_{};
};

}  // namespace effects
