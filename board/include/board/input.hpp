#pragma once

#include <cstdint>
#include "esp_err.h"

namespace board {

enum class ButtonAction : uint8_t {
    None = 0,
    ShortPress,   // Cycle effect palette/variant or trigger splash
    DoublePress,  // Lock/unlock touchscreen (prevents accidental shirt touches)
    LongPress,    // 3-second hold: enter Deep Sleep (software power off on 1.43")
    PowerPress,   // Reserved for AXP2101 software-readable power button on 1.75" board
};

// Multi-action debounced BOOT button controller (GPIO 0, active LOW).
class ButtonController {
public:
    ButtonController() = default;

    esp_err_t init();

    // Poll periodically (e.g. every 10-20 ms) with monotonic esp_timer_get_time().
    ButtonAction poll(int64_t nowUs);

    // Returns 0.0 during taps (< 0.4s), smoothly ramps 0.0 -> 1.0 toward the 3s power-off hold.
    float holdProgress(int64_t nowUs) const;

    // Blocks until BOOT button is physically released (HIGH) + debounce settle.
    void waitForRelease() const;

private:
    static constexpr int64_t kDebounceUs = 25'000;        // 25 ms debounce
    static constexpr int64_t kHoldVisualStartUs = 400'000; // Start visual dim fade at 0.4s
    static constexpr int64_t kLongPressUs = 3'000'000;    // 3.0 s hold = software power off
    static constexpr int64_t kDoubleGapUs = 300'000;      // 300 ms window for second click

    bool initialized_ = false;
    bool rawLast_ = false;
    bool stablePressed_ = false;
    int64_t rawChangedUs_ = 0;

    int64_t pressStartUs_ = 0;
    bool longFired_ = false;
    bool waitingSecondClick_ = false;
    int64_t firstReleaseUs_ = 0;
};

}  // namespace board
