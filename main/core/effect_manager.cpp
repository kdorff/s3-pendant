#include "core/effect_manager.hpp"

#include <cstring>
#include "board/board_config.hpp"
#include "esp_log.h"

namespace core {

namespace {

constexpr const char* kTag = "core::fx_mgr";

void drawTouchLockDot(board::StripBuffer& strip) {
    // Draw a subtle amber indicator dot at the wearer's 12 o'clock top when touch is locked
    constexpr int kDotCx = board::kWearerTopIndicatorX;
    constexpr int kDotCy = board::kWearerTopIndicatorY;
    constexpr int kDotR2 = 25;  // radius 5 px
    if (strip.yStart > kDotCy + 5 || (strip.yStart + strip.height) <= kDotCy - 5) {
        return;
    }
    const uint16_t amber = board::rgb565Be(255, 160, 24);
    for (uint16_t row = 0; row < strip.height; ++row) {
        const int y = static_cast<int>(strip.yStart + row);
        const int dy = y - kDotCy;
        if (dy * dy > kDotR2) {
            continue;
        }
        uint16_t* line = strip.pixels + static_cast<size_t>(row) * strip.width;
        for (int x = kDotCx - 5; x <= kDotCx + 5; ++x) {
            const int dx = x - kDotCx;
            if (dx * dx + dy * dy <= kDotR2) {
                line[x] = amber;
            }
        }
    }
}

}  // namespace

bool EffectManager::registerEffect(Effect* effect) {
    if (!effect || count_ >= kMaxEffects) {
        return false;
    }
    effects_[count_++] = effect;
    return true;
}

void EffectManager::initAll(const CircleGeometry& geom) {
    geom_ = geom;
    for (size_t i = 0; i < count_; ++i) {
        effects_[i]->init(geom_);
    }
    if (count_ > 0) {
        activeIdx_.store(0, std::memory_order_release);
        effects_[0]->onActivate();
        ESP_LOGI(kTag, "Registered %u effects; active: %s",
                 static_cast<unsigned>(count_), effects_[0]->name());
    }
}

void EffectManager::requestNextEffect() {
    if (count_ <= 1) {
        return;
    }
    pendingSwitchDelta_.fetch_add(1, std::memory_order_acq_rel);
}

void EffectManager::requestPrevEffect() {
    if (count_ <= 1) {
        return;
    }
    pendingSwitchDelta_.fetch_sub(1, std::memory_order_acq_rel);
}

void EffectManager::requestAction(EffectAction action) {
    pendingAction_.store(static_cast<uint8_t>(action), std::memory_order_release);
}

void EffectManager::updateActive(float dt, const board::ImuData& imu,
                                 const board::TouchSnapshot& touch) {
    if (count_ == 0) {
        return;
    }

    size_t idx = activeIdx_.load(std::memory_order_relaxed);
    const int8_t delta = pendingSwitchDelta_.exchange(0, std::memory_order_acq_rel);
    if (delta != 0) {
        effects_[idx]->onDeactivate();
        const int next =
            (static_cast<int>(idx) + static_cast<int>(delta) + static_cast<int>(count_) * 8) %
            static_cast<int>(count_);
        idx = static_cast<size_t>(next);
        effects_[idx]->onActivate();
        activeIdx_.store(idx, std::memory_order_release);
        ESP_LOGI(kTag, "Switched effect -> [%u] %s",
                 static_cast<unsigned>(idx), effects_[idx]->name());
    }

    const uint8_t rawAct = pendingAction_.exchange(
        static_cast<uint8_t>(EffectAction::None), std::memory_order_acq_rel);
    if (rawAct != static_cast<uint8_t>(EffectAction::None)) {
        effects_[idx]->onAction(static_cast<EffectAction>(rawAct));
    }

    effects_[idx]->update(dt, imu, touch);
}

void EffectManager::renderFrame(board::Display& display, bool touchLocked) {
    if (count_ == 0) {
        display.clearBlack();
        return;
    }

    // Latch active effect and its immutable snapshot once for the entire frame
    const size_t idx = activeIdx_.load(std::memory_order_acquire);
    Effect* fx = effects_[idx];
    fx->beginFrame();

    const uint16_t totalH = display.height();
    const uint16_t stripLines = display.maxStripLines();

    for (uint16_t y = 0; y < totalH; y += stripLines) {
        const uint16_t h = (y + stripLines <= totalH)
                               ? stripLines
                               : static_cast<uint16_t>(totalH - y);
        board::StripBuffer strip = display.beginStrip(y, h);
        fx->render(strip);
        if (touchLocked) {
            drawTouchLockDot(strip);
        }
        display.submitStrip(strip);
    }

    display.waitFrameDone();
}

const char* EffectManager::activeName() const {
    if (count_ == 0) {
        return "None";
    }
    return effects_[activeIdx_.load(std::memory_order_acquire)]->name();
}

}  // namespace core
