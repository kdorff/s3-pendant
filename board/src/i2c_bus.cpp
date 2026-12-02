#include "board/i2c_bus.hpp"

#include <cstring>
#include "board/board_config.hpp"
#include "esp_log.h"

namespace board {

namespace {
constexpr const char* kTag = "board::i2c";
}

I2cBus::~I2cBus() {
    if (busHandle_) {
        i2c_del_master_bus(busHandle_);
        busHandle_ = nullptr;
    }
    if (mutex_) {
        vSemaphoreDelete(mutex_);
        mutex_ = nullptr;
    }
}

esp_err_t I2cBus::init() {
    if (busHandle_) {
        return ESP_OK;
    }

    mutex_ = xSemaphoreCreateMutex();
    if (!mutex_) {
        return ESP_ERR_NO_MEM;
    }

    i2c_master_bus_config_t cfg = {};
    cfg.i2c_port = kI2cPort;
    cfg.sda_io_num = kPinI2cSda;
    cfg.scl_io_num = kPinI2cScl;
    cfg.clk_source = I2C_CLK_SRC_DEFAULT;
    cfg.glitch_ignore_cnt = 7;
    cfg.flags.enable_internal_pullup = true;

    esp_err_t err = i2c_new_master_bus(&cfg, &busHandle_);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "i2c_new_master_bus failed: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(kTag, "Initialized shared I2C bus on SDA=%d SCL=%d @ %lu Hz",
             static_cast<int>(kPinI2cSda), static_cast<int>(kPinI2cScl),
             static_cast<unsigned long>(kI2cFreqHz));
    return ESP_OK;
}

esp_err_t I2cBus::addDevice(uint8_t address, i2c_master_dev_handle_t* outDev,
                            uint32_t sclSpeedHz) {
    if (!busHandle_ || !outDev) {
        return ESP_ERR_INVALID_STATE;
    }

    i2c_device_config_t devCfg = {};
    devCfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    devCfg.device_address = address;
    devCfg.scl_speed_hz = (sclSpeedHz == 0) ? kI2cFreqHz : sclSpeedHz;

    return i2c_master_bus_add_device(busHandle_, &devCfg, outDev);
}

esp_err_t I2cBus::probe(uint8_t address, int timeoutMs) {
    if (!busHandle_ || !mutex_) {
        return ESP_ERR_INVALID_STATE;
    }
    if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(timeoutMs + 10)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t err = i2c_master_probe(busHandle_, address, timeoutMs);
    xSemaphoreGive(mutex_);
    return err;
}

esp_err_t I2cBus::writeReg(i2c_master_dev_handle_t dev, uint8_t reg,
                           const uint8_t* data, size_t len, int timeoutMs) {
    if (!dev || !mutex_ || len > 31) {
        return ESP_ERR_INVALID_ARG;
    }
    uint8_t txBuf[32];
    txBuf[0] = reg;
    if (len > 0 && data) {
        std::memcpy(txBuf + 1, data, len);
    }

    if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(timeoutMs + 10)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t err = i2c_master_transmit(dev, txBuf, len + 1, timeoutMs);
    xSemaphoreGive(mutex_);
    return err;
}

esp_err_t I2cBus::writeByte(i2c_master_dev_handle_t dev, uint8_t reg,
                            uint8_t value, int timeoutMs) {
    return writeReg(dev, reg, &value, 1, timeoutMs);
}

esp_err_t I2cBus::readReg(i2c_master_dev_handle_t dev, uint8_t reg,
                          uint8_t* outData, size_t len, int timeoutMs) {
    if (!dev || !mutex_ || !outData || len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(timeoutMs + 10)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t err = i2c_master_transmit_receive(dev, &reg, 1, outData, len, timeoutMs);
    xSemaphoreGive(mutex_);
    return err;
}

}  // namespace board
