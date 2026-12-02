#pragma once

#include <cstdint>
#include "board/i2c_bus.hpp"
#include "esp_err.h"

namespace board {

struct BatteryStatus {
    uint16_t millivolts = 0;     // Scaled Vbat in mV
    uint16_t pinMillivolts = 0;  // Raw calibrated ADC pin voltage in mV
    uint8_t percent = 0;
    bool charging = false;
    bool chargingKnown = false;  // True when PMIC/charge-stat pin reports charging state
    bool valid = false;
};

// Battery/power monitor: ADC divider on 1.43" board, AXP2101 PMIC on 1.75" board.
class PowerMonitor {
public:
    PowerMonitor() = default;
    ~PowerMonitor();

    PowerMonitor(const PowerMonitor&) = delete;
    PowerMonitor& operator=(const PowerMonitor&) = delete;

    esp_err_t init(I2cBus& bus);
    BatteryStatus readBattery();

    // True when software low-voltage cutoff is enabled and reading is below cutoff (< 3.30V).
    static bool isBelowCutoff(const BatteryStatus& status);

private:
    void* impl_ = nullptr;  // Opaque driver state (ADC handles on 1.43", PMIC handle on 1.75")
};

}  // namespace board
