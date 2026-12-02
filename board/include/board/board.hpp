#pragma once

#include <cstdint>
#include "board/board_config.hpp"
#include "board/display.hpp"
#include "board/i2c_bus.hpp"
#include "board/imu.hpp"
#include "board/input.hpp"
#include "board/power.hpp"
#include "board/touch.hpp"
#include "esp_err.h"

namespace board {

// Unified thin BSP facade for Waveshare ESP32-S3 AMOLED pendant boards.
class Board {
public:
    Board() = default;

    esp_err_t init();

    Display& display() { return display_; }
    TouchController& touch() { return touch_; }
    ImuSensor& imu() { return imu_; }
    ButtonController& button() { return button_; }
    PowerMonitor& power() { return power_; }
    I2cBus& i2c() { return i2c_; }

    // Step through preset AMOLED brightness levels via QSPI DCS 0x51.
    uint8_t cycleBrightness();
    void restoreBrightness();

    // Software "Off": shut down AMOLED, power down QMI8658 IMU, arm EXT0 wake on BOOT, deep sleep.
    [[noreturn]] void enterDeepSleep();

    static const char* name() { return kBoardName; }
    static constexpr bool hasPmic() { return kHasPmic; }
    static constexpr bool hasDualMic() { return kHasDualMic; }

private:
    static constexpr uint8_t kBrightnessSteps[] = {48, 112, 180, 255};
    uint8_t brightnessStepIdx_ = 2;  // Start at 180 (~70%)

    I2cBus i2c_;
    Display display_;
    TouchController touch_;
    ImuSensor imu_;
    ButtonController button_;
    PowerMonitor power_;
};

}  // namespace board
