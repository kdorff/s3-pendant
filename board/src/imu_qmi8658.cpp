#include "board/imu.hpp"

#include <utility>
#include "board/board_config.hpp"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

namespace board {

namespace {

constexpr const char* kTag = "board::qmi8658";

// QMI8658 register map
constexpr uint8_t kRegWhoAmI = 0x00;
constexpr uint8_t kRegRevision = 0x01;
constexpr uint8_t kRegCtrl1 = 0x02;
constexpr uint8_t kRegCtrl2 = 0x03;
constexpr uint8_t kRegCtrl3 = 0x04;
constexpr uint8_t kRegCtrl5 = 0x06;
constexpr uint8_t kRegCtrl7 = 0x08;
constexpr uint8_t kRegAxL = 0x35;
constexpr uint8_t kRegResetAck = 0x4D;
constexpr uint8_t kRegReset = 0x60;

constexpr uint8_t kExpectedWhoAmI = 0x05;

}  // namespace

esp_err_t ImuSensor::init(I2cBus& bus) {
    bus_ = &bus;
    esp_err_t err = bus_->addDevice(kI2cAddrImu, &dev_);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "Failed to register QMI8658 I2C device: %s", esp_err_to_name(err));
        return err;
    }

    uint8_t whoAmI = 0;
    err = bus_->readReg(dev_, kRegWhoAmI, &whoAmI, 1);
    if (err != ESP_OK || whoAmI != kExpectedWhoAmI) {
        ESP_LOGW(kTag, "QMI8658 not found at 0x%02X (err=%s, WHO_AM_I=0x%02X)",
                 kI2cAddrImu, esp_err_to_name(err), whoAmI);
        available_ = false;
        return ESP_OK;  // Non-fatal so firmware still runs if IMU is disconnected
    }

    uint8_t rev = 0;
    bus_->readReg(dev_, kRegRevision, &rev, 1);

    // 1. Wake internal 2 MHz oscillator FIRST (in case SEN_DIS=1 was set before deep sleep)
    ESP_ERROR_CHECK_WITHOUT_ABORT(bus_->writeByte(dev_, kRegCtrl1, 0x40));
    vTaskDelay(pdMS_TO_TICKS(10));

    // 2. Full software reset now that the internal clock is running
    ESP_ERROR_CHECK_WITHOUT_ABORT(bus_->writeByte(dev_, kRegReset, 0xB0));
    vTaskDelay(pdMS_TO_TICKS(25));

    uint8_t resetAck = 0;
    bus_->readReg(dev_, kRegResetAck, &resetAck, 1);

    // 3. Configure CTRL1..CTRL7 from a clean post-reset state
    // CTRL1: ADDR_AI = 1 (bit 6), BE = 0 (little-endian), SEN_DIS = 0
    ESP_ERROR_CHECK_WITHOUT_ABORT(bus_->writeByte(dev_, kRegCtrl1, 0x40));

    // CTRL2: Accel ±4g (aFS = 001 -> 0x10), ODR = 250 Hz (0x05)
    ESP_ERROR_CHECK_WITHOUT_ABORT(bus_->writeByte(dev_, kRegCtrl2, 0x15));
    accelScale_ = 4.0f / 32768.0f;  // 1 / 8192 g/LSB

    // CTRL3: Gyro ±512 dps (gFS = 101 -> 0x50), ODR = 250 Hz (0x05)
    ESP_ERROR_CHECK_WITHOUT_ABORT(bus_->writeByte(dev_, kRegCtrl3, 0x55));
    gyroScale_ = 512.0f / 32768.0f;  // 1 / 64 dps/LSB

    // CTRL5: Low-pass filter enabled (mild smoothing for accel + gyro)
    ESP_ERROR_CHECK_WITHOUT_ABORT(bus_->writeByte(dev_, kRegCtrl5, 0x11));

    // CTRL7: Enable Accelerometer (bit 0) + Gyroscope (bit 1)
    ESP_ERROR_CHECK_WITHOUT_ABORT(bus_->writeByte(dev_, kRegCtrl7, 0x03));

    // 4. Wait for MEMS gyroscope drive loop & accel startup transients to settle (~65 ms)
    vTaskDelay(pdMS_TO_TICKS(65));

    available_ = true;

    // Discard first 2 startup samples and log settled reading for diagnostics
    ImuData settled{};
    read(settled);
    vTaskDelay(pdMS_TO_TICKS(5));
    read(settled);

    ESP_LOGI(kTag,
             "QMI8658 ready at 0x%02X (rev=0x%02X, rstAck=0x%02X, a=[%.2f,%.2f,%.2f]g, gz=%.1fdps)",
             kI2cAddrImu, rev, resetAck, settled.ax, settled.ay, settled.az, settled.gz);
    return ESP_OK;
}

esp_err_t ImuSensor::read(ImuData& out) {
    out.valid = false;
    out.timestampUs = esp_timer_get_time();

    if (!available_ || !bus_ || !dev_) {
        return ESP_ERR_INVALID_STATE;
    }

    // Burst read 12 bytes: AX_L..AZ_H (6B) + GX_L..GZ_H (6B)
    uint8_t raw[12] = {};
    esp_err_t err = bus_->readReg(dev_, kRegAxL, raw, sizeof(raw), 10);
    if (err != ESP_OK) {
        return err;
    }

    const auto decodeI16 = [&](int idx) -> int16_t {
        return static_cast<int16_t>(
            static_cast<uint16_t>(raw[idx]) | (static_cast<uint16_t>(raw[idx + 1]) << 8));
    };

    float ax = static_cast<float>(decodeI16(0)) * accelScale_;
    float ay = static_cast<float>(decodeI16(2)) * accelScale_;
    const float az = static_cast<float>(decodeI16(4)) * accelScale_;

#if CONFIG_BOARD_IMU_SWAP_XY
    std::swap(ax, ay);
#endif
#if CONFIG_BOARD_IMU_INVERT_X
    ax = -ax;
#endif
#if CONFIG_BOARD_IMU_INVERT_Y
    ay = -ay;
#endif

    out.ax = ax;
    out.ay = ay;
    out.az = az;
    out.gx = static_cast<float>(decodeI16(6)) * gyroScale_;
    out.gy = static_cast<float>(decodeI16(8)) * gyroScale_;
    out.gz = static_cast<float>(decodeI16(10)) * gyroScale_;
    out.valid = true;
    return ESP_OK;
}

esp_err_t ImuSensor::powerDown() {
    if (!available_ || !bus_ || !dev_) {
        return ESP_OK;
    }
    // Disable accelerometer & gyroscope paths (CTRL7 = 0x00), then set SEN_DIS = 1 (CTRL1 = 0x41)
    // Drops QMI8658 draw from ~0.5-1 mA to ~6-20 uA while keeping I2C wakeable on next boot.
    esp_err_t err1 = bus_->writeByte(dev_, kRegCtrl7, 0x00);
    esp_err_t err2 = bus_->writeByte(dev_, kRegCtrl1, 0x41);
    available_ = false;
    ESP_LOGI(kTag, "QMI8658 placed in power-down mode (CTRL7=0x00, CTRL1=0x41)");
    return (err1 != ESP_OK) ? err1 : err2;
}

}  // namespace board
