#include "board/touch.hpp"

#include "esp_log.h"

namespace board {

namespace {
constexpr const char* kTag = "board::cst9217";
}

esp_err_t TouchController::init(I2cBus& bus) {
    bus_ = &bus;
    available_ = false;
    ESP_LOGW(kTag, "CST9217 touch driver stub (implement for Waveshare 1.75\" board)");
    return ESP_OK;
}

esp_err_t TouchController::readRawPoint(bool& outPressed, int16_t& outX, int16_t& outY) {
    outPressed = false;
    outX = 0;
    outY = 0;
    return ESP_ERR_NOT_SUPPORTED;
}

TouchSnapshot TouchController::poll(int64_t /*nowUs*/) {
    return {};
}

}  // namespace board
