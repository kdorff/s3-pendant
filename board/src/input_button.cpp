#include "board/input.hpp"

#include <algorithm>
#include "board/board_config.hpp"
#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace board {

namespace {
constexpr const char* kTag = "board::input";
}

esp_err_t ButtonController::init() {
    if (kPinBootBtn == GPIO_NUM_NC) {
        return ESP_OK;
    }

    // Reclaim GPIO 0 from RTC domain after waking from EXT0 deep sleep
    if (rtc_gpio_is_valid_gpio(kPinBootBtn)) {
        rtc_gpio_deinit(kPinBootBtn);
    }

    gpio_config_t cfg = {};
    cfg.pin_bit_mask = (1ULL << static_cast<uint32_t>(kPinBootBtn));
    cfg.mode = GPIO_MODE_INPUT;
    cfg.pull_up_en = GPIO_PULLUP_ENABLE;
    cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
    cfg.intr_type = GPIO_INTR_DISABLE;

    esp_err_t err = gpio_config(&cfg);
    if (err != ESP_OK) {
        return err;
    }

    // If user is still holding BOOT from waking up, wait briefly so wake press isn't read as a click
    if (gpio_get_level(kPinBootBtn) == 0) {
        waitForRelease();
    }

    initialized_ = true;
    ESP_LOGI(kTag, "BOOT button initialized on GPIO %d (active LOW, 3s hold = power off)",
             static_cast<int>(kPinBootBtn));
    return ESP_OK;
}

ButtonAction ButtonController::poll(int64_t nowUs) {
    if (!initialized_) {
        return ButtonAction::None;
    }

    // Active LOW: level == 0 means pressed
    const bool rawPressed = (gpio_get_level(kPinBootBtn) == 0);

    if (rawPressed != rawLast_) {
        rawLast_ = rawPressed;
        rawChangedUs_ = nowUs;
    }

    const bool prevStable = stablePressed_;
    if ((nowUs - rawChangedUs_) >= kDebounceUs) {
        stablePressed_ = rawLast_;
    }

    // Rising edge (button just pressed)
    if (stablePressed_ && !prevStable) {
        pressStartUs_ = nowUs;
        longFired_ = false;
    }

    // Held down: check long-press threshold
    if (stablePressed_ && !longFired_ && (nowUs - pressStartUs_) >= kLongPressUs) {
        longFired_ = true;
        waitingSecondClick_ = false;
        return ButtonAction::LongPress;
    }

    // Falling edge (button released)
    if (!stablePressed_ && prevStable) {
        if (!longFired_) {
            if (waitingSecondClick_ && (nowUs - firstReleaseUs_) <= kDoubleGapUs) {
                waitingSecondClick_ = false;
                return ButtonAction::DoublePress;
            }
            waitingSecondClick_ = true;
            firstReleaseUs_ = nowUs;
        }
    }

    // Double-press window expired -> emit single short press
    if (waitingSecondClick_ && !stablePressed_ && (nowUs - firstReleaseUs_) > kDoubleGapUs) {
        waitingSecondClick_ = false;
        return ButtonAction::ShortPress;
    }

    return ButtonAction::None;
}

float ButtonController::holdProgress(int64_t nowUs) const {
    if (!initialized_ || !stablePressed_ || longFired_) {
        return 0.0f;
    }
    const int64_t heldUs = nowUs - pressStartUs_;
    if (heldUs <= kHoldVisualStartUs) {
        return 0.0f;
    }
    const float span = static_cast<float>(kLongPressUs - kHoldVisualStartUs);
    return std::clamp(static_cast<float>(heldUs - kHoldVisualStartUs) / span, 0.0f, 1.0f);
}

void ButtonController::waitForRelease() const {
    if (kPinBootBtn == GPIO_NUM_NC) {
        return;
    }
    while (gpio_get_level(kPinBootBtn) == 0) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    // Debounce settle before arming EXT0 wake or starting app
    vTaskDelay(pdMS_TO_TICKS(100));
}

}  // namespace board
