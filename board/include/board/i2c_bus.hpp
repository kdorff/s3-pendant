#pragma once

#include <cstddef>
#include <cstdint>
#include "driver/i2c_master.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

namespace board {

// Thread-safe owner of the shared ESP-IDF v5.5 I2C master bus (Core 0 touch + Core 1 IMU).
class I2cBus {
public:
    I2cBus() = default;
    ~I2cBus();

    I2cBus(const I2cBus&) = delete;
    I2cBus& operator=(const I2cBus&) = delete;

    esp_err_t init();

    esp_err_t addDevice(uint8_t address, i2c_master_dev_handle_t* outDev,
                        uint32_t sclSpeedHz = 0);

    esp_err_t probe(uint8_t address, int timeoutMs = 20);

    esp_err_t writeReg(i2c_master_dev_handle_t dev, uint8_t reg,
                       const uint8_t* data, size_t len, int timeoutMs = 20);

    esp_err_t writeByte(i2c_master_dev_handle_t dev, uint8_t reg,
                        uint8_t value, int timeoutMs = 20);

    esp_err_t readReg(i2c_master_dev_handle_t dev, uint8_t reg,
                      uint8_t* outData, size_t len, int timeoutMs = 20);

    i2c_master_bus_handle_t handle() const { return busHandle_; }

private:
    i2c_master_bus_handle_t busHandle_ = nullptr;
    SemaphoreHandle_t mutex_ = nullptr;
};

}  // namespace board
