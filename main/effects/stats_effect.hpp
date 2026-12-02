#pragma once

#include <atomic>
#include <cstdint>
#include "board/power.hpp"
#include "core/effect.hpp"

namespace effects {

struct SystemTelemetry {
    board::BatteryStatus battery{};
    uint8_t brightness = 180;
    bool touchLocked = false;
    uint32_t freeInternalKb = 0;
    uint32_t uptimeSec = 0;
    float renderFps = 0.0f;
};

// Pure-black AMOLED System Status page rendered directly into DMA strips (zero framebuffer).
// Oriented upright for the active wearing orientation (CONFIG_BOARD_ORIENT_USB_UP/DOWN/LEFT/RIGHT).
class StatsEffect final : public core::Effect {
public:
    const char* name() const override { return "Status"; }

    void init(const core::CircleGeometry& geom) override;
    void onAction(core::EffectAction action) override;

    void update(float dt, const board::ImuData& imu,
                const board::TouchSnapshot& touch) override;
    void beginFrame() override;
    void render(board::StripBuffer& strip) override;

    // Called on Core 0 right before renderFrame() (no cross-core locking needed).
    void setTelemetry(const SystemTelemetry& telemetry) { telemetry_ = telemetry; }

private:
    core::CircleGeometry geom_{};
    SystemTelemetry telemetry_{};

    // Cached formatted text lines rebuilt once per frame in beginFrame()
    char voltageLine_[16] = "--.-- V";
    char chargeLine_[24] = "CHG: N/A";
    char boardLine_[24] = "BOARD  1.43";
    char brightLine_[24] = "BRIGHT 70%";
    char touchLine_[24] = "TOUCH  UNLOCKED";
    char cutoffLine_[24] = "CUTOFF 3.30 V";
    char sramLine_[24] = "SRAM   --- KB";
    char uptimeLine_[24] = "UPTIME 00:00:00";

    uint16_t arcColorBe_ = 0;
    uint16_t arcTrackBe_ = 0;
    float batteryFraction_ = 0.0f;
    std::atomic<bool> showPinMv_{false};  // Toggle raw pin mV readout via BOOT short press
};

}  // namespace effects
