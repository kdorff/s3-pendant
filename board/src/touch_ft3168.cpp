#include "board/touch.hpp"

#include <algorithm>
#include <cstdlib>
#include "board/board_config.hpp"
#include "esp_log.h"
#include "sdkconfig.h"

namespace board {

namespace {

constexpr const char* kTag = "board::ft3168";
constexpr uint8_t kRegTdStatus = 0x02;

constexpr int16_t kSwipeMinDistancePx = 64;
constexpr int64_t kSwipeMaxDurationUs = 600'000;
constexpr int16_t kTapMaxDistancePx = 24;
constexpr int64_t kTapMaxDurationUs = 300'000;

// Map a raw native-panel swipe into the wearer's visual frame based on USB port orientation.
TouchGesture mapSwipeToWearer(TouchGesture raw) {
#if defined(CONFIG_BOARD_ORIENT_USB_UP)
    switch (raw) {
        case TouchGesture::SwipeDown:  return TouchGesture::SwipeLeft;
        case TouchGesture::SwipeUp:    return TouchGesture::SwipeRight;
        case TouchGesture::SwipeLeft:  return TouchGesture::SwipeUp;
        case TouchGesture::SwipeRight: return TouchGesture::SwipeDown;
        default: return raw;
    }
#elif defined(CONFIG_BOARD_ORIENT_USB_DOWN)
    switch (raw) {
        case TouchGesture::SwipeUp:    return TouchGesture::SwipeLeft;
        case TouchGesture::SwipeDown:  return TouchGesture::SwipeRight;
        case TouchGesture::SwipeRight: return TouchGesture::SwipeUp;
        case TouchGesture::SwipeLeft:  return TouchGesture::SwipeDown;
        default: return raw;
    }
#elif defined(CONFIG_BOARD_ORIENT_USB_RIGHT)
    switch (raw) {
        case TouchGesture::SwipeLeft:  return TouchGesture::SwipeRight;
        case TouchGesture::SwipeRight: return TouchGesture::SwipeLeft;
        case TouchGesture::SwipeUp:    return TouchGesture::SwipeDown;
        case TouchGesture::SwipeDown:  return TouchGesture::SwipeUp;
        default: return raw;
    }
#else
    return raw;
#endif
}

}  // namespace

esp_err_t TouchController::init(I2cBus& bus) {
    bus_ = &bus;
    esp_err_t err = bus_->addDevice(kI2cAddrTouch, &dev_);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "Failed to register FT3168 I2C device: %s", esp_err_to_name(err));
        return err;
    }

    if (bus_->probe(kI2cAddrTouch) == ESP_OK) {
        available_ = true;
        ESP_LOGI(kTag, "FT3168/FT6146 touch controller detected at 0x%02X", kI2cAddrTouch);
    } else {
        // FT3168 may sleep until first touch on some revisions; allow polling to continue
        available_ = true;
        ESP_LOGW(kTag, "Touch 0x%02X did not ACK probe (may be in low-power monitor mode)",
                 kI2cAddrTouch);
    }
    return ESP_OK;
}

esp_err_t TouchController::readRawPoint(bool& outPressed, int16_t& outX, int16_t& outY) {
    outPressed = false;
    if (!bus_ || !dev_) {
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t buf[5] = {};
    esp_err_t err = bus_->readReg(dev_, kRegTdStatus, buf, sizeof(buf), 10);
    if (err != ESP_OK) {
        return err;
    }

    const uint8_t points = buf[0] & 0x0FU;
    if (points == 0 || points > 2) {
        return ESP_OK;
    }

    int16_t x = static_cast<int16_t>(((buf[1] & 0x0FU) << 8) | buf[2]);
    int16_t y = static_cast<int16_t>(((buf[3] & 0x0FU) << 8) | buf[4]);

#if CONFIG_BOARD_TOUCH_SWAP_XY
    std::swap(x, y);
#endif
#if CONFIG_BOARD_TOUCH_INVERT_X
    x = static_cast<int16_t>((kDisplayWidth - 1) - x);
#endif
#if CONFIG_BOARD_TOUCH_INVERT_Y
    y = static_cast<int16_t>((kDisplayHeight - 1) - y);
#endif

    outX = std::clamp<int16_t>(x, 0, kDisplayWidth - 1);
    outY = std::clamp<int16_t>(y, 0, kDisplayHeight - 1);
    outPressed = true;
    return ESP_OK;
}

TouchSnapshot TouchController::poll(int64_t nowUs) {
    TouchSnapshot snap;
    if (!available_ || locked_.load(std::memory_order_relaxed)) {
        wasPressed_ = false;
        swipeDispatched_ = false;
        return snap;
    }

    bool pressed = false;
    int16_t x = 0;
    int16_t y = 0;
    if (readRawPoint(pressed, x, y) != ESP_OK) {
        return snap;
    }

    if (pressed) {
        snap.pressed = true;
        snap.x = x;
        snap.y = y;

        if (!wasPressed_) {
            wasPressed_ = true;
            swipeDispatched_ = false;
            startX_ = x;
            startY_ = y;
            pressStartUs_ = nowUs;
        }
        lastX_ = x;
        lastY_ = y;

        // Early swipe recognition once finger travels well past threshold
        if (!swipeDispatched_ && (nowUs - pressStartUs_) <= kSwipeMaxDurationUs) {
            const int16_t dx = static_cast<int16_t>(x - startX_);
            const int16_t dy = static_cast<int16_t>(y - startY_);
            const int16_t adx = static_cast<int16_t>(std::abs(dx));
            const int16_t ady = static_cast<int16_t>(std::abs(dy));
            if (adx >= kSwipeMinDistancePx * 2 || ady >= kSwipeMinDistancePx * 2) {
                swipeDispatched_ = true;
                TouchGesture raw = TouchGesture::None;
                if (adx >= ady) {
                    raw = (dx < 0) ? TouchGesture::SwipeLeft : TouchGesture::SwipeRight;
                } else {
                    raw = (dy < 0) ? TouchGesture::SwipeUp : TouchGesture::SwipeDown;
                }
                snap.gesture = mapSwipeToWearer(raw);
            }
        }
    } else if (wasPressed_) {
        // Finger lifted: evaluate gesture if not already fired
        wasPressed_ = false;
        if (!swipeDispatched_) {
            const int64_t elapsed = nowUs - pressStartUs_;
            const int16_t dx = static_cast<int16_t>(lastX_ - startX_);
            const int16_t dy = static_cast<int16_t>(lastY_ - startY_);
            const int16_t adx = static_cast<int16_t>(std::abs(dx));
            const int16_t ady = static_cast<int16_t>(std::abs(dy));

            if (elapsed <= kSwipeMaxDurationUs &&
                (adx >= kSwipeMinDistancePx || ady >= kSwipeMinDistancePx)) {
                TouchGesture raw = TouchGesture::None;
                if (adx >= ady) {
                    raw = (dx < 0) ? TouchGesture::SwipeLeft : TouchGesture::SwipeRight;
                } else {
                    raw = (dy < 0) ? TouchGesture::SwipeUp : TouchGesture::SwipeDown;
                }
                snap.gesture = mapSwipeToWearer(raw);
            } else if (elapsed <= kTapMaxDurationUs &&
                       adx <= kTapMaxDistancePx && ady <= kTapMaxDistancePx) {
                snap.gesture = TouchGesture::Tap;
                snap.x = lastX_;
                snap.y = lastY_;
            }
        }
        swipeDispatched_ = false;
    }

    return snap;
}

}  // namespace board
