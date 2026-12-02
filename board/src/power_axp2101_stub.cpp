#include "board/power.hpp"

#include "esp_log.h"

namespace board {

namespace {
constexpr const char* kTag = "board::axp2101";
}

PowerMonitor::~PowerMonitor() = default;

esp_err_t PowerMonitor::init(I2cBus& /*bus*/) {
    ESP_LOGW(kTag, "AXP2101 PMIC driver stub (implement for Waveshare 1.75\" board)");
    return ESP_OK;
}

BatteryStatus PowerMonitor::readBattery() {
    return {};
}

bool PowerMonitor::isBelowCutoff(const BatteryStatus& /*status*/) {
    return false;  // AXP2101 handles hardware UVLO/cutoff on 1.75" board
}

}  // namespace board
