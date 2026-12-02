#include "board/board.hpp"

#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "esp_log.h"
#include "esp_sleep.h"

namespace board {

namespace {
constexpr const char* kTag = "board";
}

esp_err_t Board::init() {
    const esp_sleep_wakeup_cause_t wakeCause = esp_sleep_get_wakeup_cause();
    if (wakeCause == ESP_SLEEP_WAKEUP_EXT0) {
        ESP_LOGI(kTag, "Woke from Deep Sleep via BOOT button (%s)", kBoardName);
    } else {
        ESP_LOGI(kTag, "Initializing %s", kBoardName);
    }

    esp_err_t err = i2c_.init();
    if (err != ESP_OK) {
        return err;
    }

    err = display_.init();
    if (err != ESP_OK) {
        return err;
    }
    display_.setBrightness(kBrightnessSteps[brightnessStepIdx_]);

    // Peripherals degrade gracefully if absent on bench
    ESP_ERROR_CHECK_WITHOUT_ABORT(touch_.init(i2c_));
    ESP_ERROR_CHECK_WITHOUT_ABORT(imu_.init(i2c_));
    ESP_ERROR_CHECK_WITHOUT_ABORT(button_.init());
    ESP_ERROR_CHECK_WITHOUT_ABORT(power_.init(i2c_));

    const BatteryStatus bat = power_.readBattery();
    if (bat.valid) {
        ESP_LOGI(kTag, "Battery: %u mV (pin=%u mV, ~%u%%, cutoff=%u mV)",
                 bat.millivolts, bat.pinMillivolts, bat.percent, kBatCutoffMv);
        if (PowerMonitor::isBelowCutoff(bat)) {
            // Confirm across 2 more readings so a brief wake inrush doesn't false-trigger
            bool confirmedLow = true;
            for (int i = 0; i < 2; ++i) {
                vTaskDelay(pdMS_TO_TICKS(50));
                const BatteryStatus check = power_.readBattery();
                if (!PowerMonitor::isBelowCutoff(check)) {
                    confirmedLow = false;
                    break;
                }
            }
            if (confirmedLow) {
                ESP_LOGW(kTag,
                         "Battery critically low (%u mV < %u mV) at boot — returning to Deep Sleep",
                         bat.millivolts, kBatCutoffMv);
                enterDeepSleep();
            }
        }
    }

    return ESP_OK;
}

uint8_t Board::cycleBrightness() {
    constexpr uint8_t kNumSteps = sizeof(kBrightnessSteps) / sizeof(kBrightnessSteps[0]);
    brightnessStepIdx_ = static_cast<uint8_t>((brightnessStepIdx_ + 1) % kNumSteps);
    const uint8_t level = kBrightnessSteps[brightnessStepIdx_];
    display_.setBrightness(level);
    ESP_LOGI(kTag, "AMOLED brightness -> %u/255", level);
    return level;
}

void Board::restoreBrightness() {
    display_.setBrightness(kBrightnessSteps[brightnessStepIdx_]);
}

void Board::enterDeepSleep() {
    ESP_LOGI(kTag, "Entering Software Off (Deep Sleep)...");

    // 1. Kill display first for immediate visual power-off feedback
    display_.powerOff();

    // 2. Put QMI8658 IMU into ultra-low-power power-down mode (~6-20 uA)
    imu_.powerDown();

    // 3. Wait for user to release BOOT button so EXT0 LOW-level trigger doesn't wake immediately
    button_.waitForRelease();

    // 4. Arm EXT0 wake-up on BOOT (GPIO 0, active LOW) and preserve GPIO holds during deep sleep
    if (kPinBootBtn != GPIO_NUM_NC && rtc_gpio_is_valid_gpio(kPinBootBtn)) {
        rtc_gpio_init(kPinBootBtn);
        rtc_gpio_set_direction(kPinBootBtn, RTC_GPIO_MODE_INPUT_ONLY);
        rtc_gpio_pullup_en(kPinBootBtn);
        rtc_gpio_pulldown_dis(kPinBootBtn);
        ESP_ERROR_CHECK(esp_sleep_enable_ext0_wakeup(kPinBootBtn, 0));
    }
    gpio_deep_sleep_hold_en();

    ESP_LOGI(kTag, "Goodnight (press BOOT or RST to wake)");
    esp_deep_sleep_start();
}

}  // namespace board
