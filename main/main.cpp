#include <atomic>
#include <cstdint>

#include "board/board.hpp"
#include "core/effect_manager.hpp"
#include "core/triple_buffer.hpp"
#include "effects/eye_effect.hpp"
#include "effects/fire_effect.hpp"
#include "effects/fluid_effect.hpp"
#include "effects/shader_flame_effect.hpp"
#include "effects/stats_effect.hpp"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace {

constexpr const char* kTag = "pendant";

struct AppContext {
    board::Board board;
    core::EffectManager effects;
    core::TripleBuffer<board::TouchSnapshot> touchChannel;
    std::atomic<uint32_t> physicsSteps{0};
    std::atomic<bool> shuttingDown{false};
    std::atomic<bool> physicsHalted{false};

    effects::FluidEffect fluidSim;
    effects::EyeEffect livingEye;
    effects::FireEffect livingFlame;
    effects::ShaderFlameEffect shaderFlame;
    effects::StatsEffect statsPage;
};

AppContext gApp;

// Core 0: High-FPS QSPI DMA strip rendering + capacitive touch / swipe + BOOT button polling
void renderTask(void* /*arg*/) {
    ESP_LOGI(kTag, "Render task started on Core %d", xPortGetCoreID());

    uint32_t frameCount = 0;
    int64_t lastStatsUs = esp_timer_get_time();
    int64_t lastBatPollUs = 0;  // Sample immediately on first loop so Stats page has live data
    int64_t lastTouchPollUs = 0;
    bool wasDimmingHold = false;
    uint8_t lowBatStreak = 0;
    board::BatteryStatus lastBat = gApp.board.power().readBattery();
    float lastFps = 0.0f;

    auto triggerDeepSleep = []() {
        gApp.shuttingDown.store(true, std::memory_order_release);
        for (int i = 0; i < 20 && !gApp.physicsHalted.load(std::memory_order_acquire); ++i) {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
        gApp.board.enterDeepSleep();  // [[noreturn]]
    };

    while (true) {
        const int64_t nowUs = esp_timer_get_time();

        // 1. Poll BOOT button (short=palette/splash, double=touch lock, 3s hold=Deep Sleep power off)
        switch (gApp.board.button().poll(nowUs)) {
            case board::ButtonAction::ShortPress:
                gApp.effects.requestAction(core::EffectAction::CycleVariant);
                break;
            case board::ButtonAction::DoublePress: {
                const bool locked = !gApp.board.touch().isLocked();
                gApp.board.touch().setLocked(locked);
                ESP_LOGI(kTag, "Touchscreen %s", locked ? "LOCKED" : "UNLOCKED");
                break;
            }
            case board::ButtonAction::LongPress:
                triggerDeepSleep();
                break;
            case board::ButtonAction::PowerPress:
            case board::ButtonAction::None:
                break;
        }

        // Smooth visual dim-down preview while holding BOOT toward the 3-second power-off
        const float holdProg = gApp.board.button().holdProgress(nowUs);
        if (holdProg > 0.0f) {
            const uint8_t baseBright = gApp.board.display().brightness();
            const uint8_t dimmed = static_cast<uint8_t>(
                static_cast<float>(baseBright) * (1.0f - 0.88f * holdProg));
            gApp.board.display().setTransientBrightness(dimmed);
            wasDimmingHold = true;
        } else if (wasDimmingHold) {
            // Released before 3 seconds: restore user's chosen brightness immediately
            gApp.board.restoreBrightness();
            wasDimmingHold = false;
        }

        // 2. Rate-limit FT3168 touch I2C polling to ~60 Hz (minimizes I2C contention with Core 1 IMU)
        if ((nowUs - lastTouchPollUs) >= 16'000) {
            lastTouchPollUs = nowUs;
            const board::TouchSnapshot touch = gApp.board.touch().poll(nowUs);
            if (touch.gesture == board::TouchGesture::SwipeLeft) {
                gApp.effects.requestNextEffect();
            } else if (touch.gesture == board::TouchGesture::SwipeRight) {
                gApp.effects.requestPrevEffect();
            } else if (touch.gesture == board::TouchGesture::SwipeDown) {
                gApp.board.cycleBrightness();
            }

            // Publish live touch contact to Core 1 (wait-free triple buffer)
            gApp.touchChannel.back() = touch;
            gApp.touchChannel.publish();
        }

        // 3. Feed live system telemetry into Stats page (Core 0 only) and render active effect
        const bool onStatsPage =
            (gApp.effects.activeIndex() + 1 == gApp.effects.count());
        if (onStatsPage) {
            effects::SystemTelemetry tel;
            tel.battery = lastBat;
            tel.brightness = gApp.board.display().brightness();
            tel.touchLocked = gApp.board.touch().isLocked();
            tel.freeInternalKb =
                heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024U;
            tel.uptimeSec = static_cast<uint32_t>(nowUs / 1'000'000LL);
            tel.renderFps = lastFps;
            gApp.statsPage.setTelemetry(tel);
        }

        // Stream full 466x466 frame via double-buffered internal-SRAM QSPI DMA strips
        gApp.effects.renderFrame(gApp.board.display(), gApp.board.touch().isLocked());
        ++frameCount;

        // 4. Periodic battery voltage check & 3.3V LiPo protection cutoff (1.43" board)
        // Refresh every 1s while viewing Stats page, otherwise every kBatSampleIntervalS (5s).
        const int64_t batIntervalUs =
            onStatsPage ? 1'000'000LL
                        : (static_cast<int64_t>(board::kBatSampleIntervalS) * 1'000'000LL);
        if ((nowUs - lastBatPollUs) >= batIntervalUs) {
            lastBatPollUs = nowUs;
            lastBat = gApp.board.power().readBattery();
            if (board::PowerMonitor::isBelowCutoff(lastBat)) {
                ++lowBatStreak;
                ESP_LOGW(kTag, "Low battery: %u mV (pin=%u mV) [%u/%u before cutoff]",
                         lastBat.millivolts, lastBat.pinMillivolts,
                         lowBatStreak, board::kBatCutoffConsecutive);
                if (lowBatStreak >= board::kBatCutoffConsecutive) {
                    ESP_LOGW(kTag, "Battery below %u mV cutoff — entering Deep Sleep to protect LiPo",
                             board::kBatCutoffMv);
                    triggerDeepSleep();
                }
            } else if (lastBat.valid && lastBat.millivolts >= (board::kBatCutoffMv + 50)) {
                lowBatStreak = 0;
            }
        }

        // Periodic Render FPS, Physics Hz, Battery & SRAM telemetry every 5 seconds
        const int64_t elapsedUs = nowUs - lastStatsUs;
        if (elapsedUs >= 5'000'000) {
            const float elapsedSec = static_cast<float>(elapsedUs) * 1e-6f;
            lastFps = static_cast<float>(frameCount) / elapsedSec;
            const uint32_t phys = gApp.physicsSteps.exchange(0, std::memory_order_relaxed);
            const float physHz = static_cast<float>(phys) / elapsedSec;
            const size_t freeInternal =
                heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
            if (lastBat.valid) {
                ESP_LOGI(kTag, "[%s] %.1f FPS | Phys: %.1f Hz | Bat: %u mV (pin=%u mV, %u%%) | SRAM: %u KB",
                         gApp.effects.activeName(), lastFps, physHz,
                         lastBat.millivolts, lastBat.pinMillivolts, lastBat.percent,
                         static_cast<unsigned>(freeInternal / 1024));
            } else {
                ESP_LOGI(kTag, "[%s] %.1f FPS | Phys: %.1f Hz | SRAM: %u KB",
                         gApp.effects.activeName(), lastFps, physHz,
                         static_cast<unsigned>(freeInternal / 1024));
            }
            frameCount = 0;
            lastStatsUs = nowUs;
        }
    }
}

// Core 1: QMI8658 IMU sampling + active effect physics simulation (~125 Hz)
void physicsTask(void* /*arg*/) {
    ESP_LOGI(kTag, "Physics task started on Core %d", xPortGetCoreID());

    constexpr TickType_t kPeriodTicks = pdMS_TO_TICKS(8);  // 125 Hz physics step
    TickType_t lastWake = xTaskGetTickCount();
    int64_t lastStepUs = esp_timer_get_time();

    board::ImuData imu{};

    while (true) {
        if (gApp.shuttingDown.load(std::memory_order_acquire)) {
            gApp.physicsHalted.store(true, std::memory_order_release);
            vTaskSuspend(nullptr);
        }

        const int64_t nowUs = esp_timer_get_time();
        const float dt = static_cast<float>(nowUs - lastStepUs) * 1e-6f;
        lastStepUs = nowUs;

        gApp.board.imu().read(imu);

        const bool newTouch = gApp.touchChannel.acquire();
        board::TouchSnapshot touch = gApp.touchChannel.front();
        if (!newTouch) {
            touch.gesture = board::TouchGesture::None;
        }

        gApp.effects.updateActive(dt, imu, touch);
        gApp.physicsSteps.fetch_add(1, std::memory_order_relaxed);

        vTaskDelayUntil(&lastWake, kPeriodTicks);
    }
}

}  // namespace

extern "C" void app_main(void) {
    ESP_LOGI(kTag, "Booting S3-Pendant firmware (%s)", board::Board::name());

    ESP_ERROR_CHECK(gApp.board.init());

    gApp.touchChannel.reset({});

    // Register effects: Fluid Sim (default), Living Eye, Living Flame, Shader Flame, Status last
    gApp.effects.registerEffect(&gApp.fluidSim);
    gApp.effects.registerEffect(&gApp.livingEye);
    gApp.effects.registerEffect(&gApp.livingFlame);
    gApp.effects.registerEffect(&gApp.shaderFlame);
    gApp.effects.registerEffect(&gApp.statsPage);

    const core::CircleGeometry geom{
        .width = board::kDisplayWidth,
        .height = board::kDisplayHeight,
        .cx = board::kDisplayCenterX,
        .cy = board::kDisplayCenterY,
        .radius = board::kDisplayRadius,
    };
    gApp.effects.initAll(geom);

    // Core 0: QSPI DMA strip rendering + touch + BOOT button
    xTaskCreatePinnedToCore(renderTask, "render_task", 6144, nullptr, 4, nullptr, 0);

    // Core 1: QMI8658 IMU sampling + active effect physics loop
    xTaskCreatePinnedToCore(physicsTask, "physics_task", 6144, nullptr, 4, nullptr, 1);
}
