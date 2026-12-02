#pragma once

#include <atomic>
#include <cstdint>
#include "board/i2c_bus.hpp"
#include "driver/i2c_master.h"
#include "esp_err.h"

namespace board {

enum class TouchGesture : uint8_t {
    None = 0,
    Tap,
    SwipeLeft,
    SwipeRight,
    SwipeUp,
    SwipeDown,
};

struct TouchSnapshot {
    bool pressed = false;
    int16_t x = 0;
    int16_t y = 0;
    TouchGesture gesture = TouchGesture::None;
};

// Capacitive touch + swipe gesture recognizer (FT3168/FT6146 on 1.43", CST9217 on 1.75").
class TouchController {
public:
    TouchController() = default;

    esp_err_t init(I2cBus& bus);

    // Poll controller from Core 0. Returns current contact state + any gesture completed this tick.
    TouchSnapshot poll(int64_t nowUs);

    void setLocked(bool locked) { locked_.store(locked, std::memory_order_relaxed); }
    bool isLocked() const { return locked_.load(std::memory_order_relaxed); }
    bool isAvailable() const { return available_; }

private:
    esp_err_t readRawPoint(bool& outPressed, int16_t& outX, int16_t& outY);

    I2cBus* bus_ = nullptr;
    i2c_master_dev_handle_t dev_ = nullptr;
    bool available_ = false;
    std::atomic<bool> locked_{false};

    // Gesture tracking state (Core 0 only)
    bool wasPressed_ = false;
    int16_t startX_ = 0;
    int16_t startY_ = 0;
    int16_t lastX_ = 0;
    int16_t lastY_ = 0;
    int64_t pressStartUs_ = 0;
    bool swipeDispatched_ = false;
};

}  // namespace board
