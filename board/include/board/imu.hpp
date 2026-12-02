#pragma once

#include <cstdint>
#include "board/i2c_bus.hpp"
#include "driver/i2c_master.h"
#include "esp_err.h"

namespace board {

struct ImuData {
    // Screen-aligned gravity-pulling acceleration in g:
    // +ax pulls right (+X on screen), +ay pulls down (+Y on screen, bottom of pendant).
    float ax = 0.0f;
    float ay = 1.0f;
    float az = 0.0f;
    float gx = 0.0f;  // Gyroscope X in deg/s
    float gy = 0.0f;  // Gyroscope Y in deg/s
    float gz = 0.0f;  // Gyroscope Z in deg/s
    int64_t timestampUs = 0;
    bool valid = false;
};

// QMI8658 6-axis IMU driver (shared by Waveshare 1.43" and 1.75" boards).
class ImuSensor {
public:
    ImuSensor() = default;

    esp_err_t init(I2cBus& bus);
    esp_err_t read(ImuData& out);
    esp_err_t powerDown();

    bool isAvailable() const { return available_; }

private:
    I2cBus* bus_ = nullptr;
    i2c_master_dev_handle_t dev_ = nullptr;
    bool available_ = false;
    float accelScale_ = 1.0f / 8192.0f;  // ±4g default
    float gyroScale_ = 1.0f / 64.0f;     // ±512 dps default
};

}  // namespace board
