#include "effects/stats_effect.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include "board/board_config.hpp"

namespace effects {

namespace {

constexpr float kTwoPi = 6.2831853f;
constexpr float kHalfPi = 1.5707963f;

// Clean 5x7 uppercase + digit + symbol bitmap font (column-major, 5 columns x 7 rows, bit 0 = top)
struct Glyph {
    char ch;
    uint8_t col[5];
};

constexpr Glyph kFont[] = {
    {' ', {0x00, 0x00, 0x00, 0x00, 0x00}},
    {'%', {0x23, 0x13, 0x08, 0x64, 0x62}},
    {'(', {0x00, 0x1C, 0x22, 0x41, 0x00}},
    {')', {0x00, 0x41, 0x22, 0x1C, 0x00}},
    {'-', {0x08, 0x08, 0x08, 0x08, 0x08}},
    {'.', {0x00, 0x60, 0x60, 0x00, 0x00}},
    {'/', {0x20, 0x10, 0x08, 0x04, 0x02}},
    {'0', {0x3E, 0x51, 0x49, 0x45, 0x3E}},
    {'1', {0x00, 0x42, 0x7F, 0x40, 0x00}},
    {'2', {0x42, 0x61, 0x51, 0x49, 0x46}},
    {'3', {0x21, 0x41, 0x45, 0x4B, 0x31}},
    {'4', {0x18, 0x14, 0x12, 0x7F, 0x10}},
    {'5', {0x27, 0x45, 0x45, 0x45, 0x39}},
    {'6', {0x3C, 0x4A, 0x49, 0x49, 0x30}},
    {'7', {0x01, 0x71, 0x09, 0x05, 0x03}},
    {'8', {0x36, 0x49, 0x49, 0x49, 0x36}},
    {'9', {0x06, 0x49, 0x49, 0x29, 0x1E}},
    {':', {0x00, 0x36, 0x36, 0x00, 0x00}},
    {'A', {0x7E, 0x11, 0x11, 0x11, 0x7E}},
    {'B', {0x7F, 0x49, 0x49, 0x49, 0x36}},
    {'C', {0x3E, 0x41, 0x41, 0x41, 0x22}},
    {'D', {0x7F, 0x41, 0x41, 0x22, 0x1C}},
    {'E', {0x7F, 0x49, 0x49, 0x49, 0x41}},
    {'F', {0x7F, 0x09, 0x09, 0x09, 0x01}},
    {'G', {0x3E, 0x41, 0x49, 0x49, 0x7A}},
    {'H', {0x7F, 0x08, 0x08, 0x08, 0x7F}},
    {'I', {0x00, 0x41, 0x7F, 0x41, 0x00}},
    {'J', {0x20, 0x40, 0x41, 0x3F, 0x01}},
    {'K', {0x7F, 0x08, 0x14, 0x22, 0x41}},
    {'L', {0x7F, 0x40, 0x40, 0x40, 0x40}},
    {'M', {0x7F, 0x02, 0x0C, 0x02, 0x7F}},
    {'N', {0x7F, 0x04, 0x08, 0x10, 0x7F}},
    {'O', {0x3E, 0x41, 0x41, 0x41, 0x3E}},
    {'P', {0x7F, 0x09, 0x09, 0x09, 0x06}},
    {'Q', {0x3E, 0x41, 0x51, 0x21, 0x5E}},
    {'R', {0x7F, 0x09, 0x19, 0x29, 0x46}},
    {'S', {0x46, 0x49, 0x49, 0x49, 0x31}},
    {'T', {0x01, 0x01, 0x7F, 0x01, 0x01}},
    {'U', {0x3F, 0x40, 0x40, 0x40, 0x3F}},
    {'V', {0x1F, 0x20, 0x40, 0x20, 0x1F}},
    {'W', {0x3F, 0x40, 0x38, 0x40, 0x3F}},
    {'X', {0x63, 0x14, 0x08, 0x14, 0x63}},
    {'Y', {0x07, 0x08, 0x70, 0x08, 0x07}},
    {'Z', {0x61, 0x51, 0x49, 0x45, 0x43}},
};

const uint8_t* findGlyph(char c) {
    if (c >= 'a' && c <= 'z') {
        c = static_cast<char>(c - 'a' + 'A');
    }
    for (const Glyph& g : kFont) {
        if (g.ch == c) {
            return g.col;
        }
    }
    return kFont[0].col;
}

// Plot a wearer-frame pixel (wx, wy) into the active native strip if it falls inside [yStart, yEnd).
inline void plotWearerPixel(board::StripBuffer& strip, int wx, int wy, uint16_t colorBe) {
    if (wx < 0 || wx >= board::kDisplayWidth || wy < 0 || wy >= board::kDisplayHeight) {
        return;
    }

#if defined(CONFIG_BOARD_ORIENT_USB_UP)
    const int nx = wy;
    const int ny = (board::kDisplayHeight - 1) - wx;
#elif defined(CONFIG_BOARD_ORIENT_USB_DOWN)
    const int nx = (board::kDisplayWidth - 1) - wy;
    const int ny = wx;
#elif defined(CONFIG_BOARD_ORIENT_USB_RIGHT)
    const int nx = (board::kDisplayWidth - 1) - wx;
    const int ny = (board::kDisplayHeight - 1) - wy;
#else  // CONFIG_BOARD_ORIENT_USB_LEFT (native 0 deg)
    const int nx = wx;
    const int ny = wy;
#endif

    const int relY = ny - static_cast<int>(strip.yStart);
    if (relY < 0 || relY >= static_cast<int>(strip.height)) {
        return;
    }
    strip.pixels[static_cast<size_t>(relY) * strip.width + nx] = colorBe;
}

// Convert native pixel (nx, ny) -> wearer coordinates (wx, wy).
inline void nativeToWearer(int nx, int ny, int& wx, int& wy) {
#if defined(CONFIG_BOARD_ORIENT_USB_UP)
    wx = (board::kDisplayHeight - 1) - ny;
    wy = nx;
#elif defined(CONFIG_BOARD_ORIENT_USB_DOWN)
    wx = ny;
    wy = (board::kDisplayWidth - 1) - nx;
#elif defined(CONFIG_BOARD_ORIENT_USB_RIGHT)
    wx = (board::kDisplayWidth - 1) - nx;
    wy = (board::kDisplayHeight - 1) - ny;
#else
    wx = nx;
    wy = ny;
#endif
}

// Draw centered string in wearer coordinates, clipped strictly to the active strip.
void drawCenteredText(board::StripBuffer& strip, int centerX, int topY, int scale,
                      const char* text, uint16_t colorBe) {
    const int len = static_cast<int>(std::strlen(text));
    if (len == 0) {
        return;
    }
    const int charStep = 6 * scale;
    const int totalW = len * charStep - scale;
    const int startX = centerX - (totalW / 2);

    // Quick bounding-box strip reject for wearer-frame orientation
#if defined(CONFIG_BOARD_ORIENT_USB_UP)
    const int stripWxMin = (board::kDisplayHeight - 1) - (strip.yStart + strip.height - 1);
    const int stripWxMax = (board::kDisplayHeight - 1) - strip.yStart;
    if (startX + totalW <= stripWxMin || startX > stripWxMax) {
        return;
    }
#elif defined(CONFIG_BOARD_ORIENT_USB_DOWN)
    const int stripWxMin = strip.yStart;
    const int stripWxMax = strip.yStart + strip.height - 1;
    if (startX + totalW <= stripWxMin || startX > stripWxMax) {
        return;
    }
#elif defined(CONFIG_BOARD_ORIENT_USB_RIGHT)
    const int stripWyMin = (board::kDisplayHeight - 1) - (strip.yStart + strip.height - 1);
    const int stripWyMax = (board::kDisplayHeight - 1) - strip.yStart;
    if (topY + 7 * scale <= stripWyMin || topY > stripWyMax) {
        return;
    }
#else
    const int stripWyMin = strip.yStart;
    const int stripWyMax = strip.yStart + strip.height - 1;
    if (topY + 7 * scale <= stripWyMin || topY > stripWyMax) {
        return;
    }
#endif

    for (int i = 0; i < len; ++i) {
        const int gx0 = startX + i * charStep;
        const uint8_t* cols = findGlyph(text[i]);
        for (int c = 0; c < 5; ++c) {
            const uint8_t bits = cols[c];
            if (bits == 0) {
                continue;
            }
            for (int r = 0; r < 7; ++r) {
                if ((bits & (1U << r)) == 0) {
                    continue;
                }
                const int px0 = gx0 + c * scale;
                const int py0 = topY + r * scale;
                for (int sy = 0; sy < scale; ++sy) {
                    for (int sx = 0; sx < scale; ++sx) {
                        plotWearerPixel(strip, px0 + sx, py0 + sy, colorBe);
                    }
                }
            }
        }
    }
}

void drawHorizontalRule(board::StripBuffer& strip, int x0, int x1, int y, uint16_t colorBe) {
    for (int wx = x0; wx <= x1; ++wx) {
        plotWearerPixel(strip, wx, y, colorBe);
    }
}

}  // namespace

void StatsEffect::init(const core::CircleGeometry& geom) {
    geom_ = geom;
    arcTrackBe_ = board::rgb565Be(24, 34, 44);
}

void StatsEffect::onAction(core::EffectAction action) {
    if (action == core::EffectAction::CycleVariant) {
        showPinMv_.store(!showPinMv_.load(std::memory_order_relaxed), std::memory_order_relaxed);
    }
}

void StatsEffect::update(float /*dt*/, const board::ImuData& /*imu*/,
                         const board::TouchSnapshot& /*touch*/) {
    // Pure status view — telemetry is updated directly on Core 0
}

void StatsEffect::beginFrame() {
    const auto& bat = telemetry_.battery;
    if (bat.valid) {
        const unsigned wholeV = bat.millivolts / 1000U;
        const unsigned fracV = (bat.millivolts % 1000U) / 10U;
        std::snprintf(voltageLine_, sizeof(voltageLine_), "%u.%02u V", wholeV, fracV);

        if (bat.chargingKnown) {
            std::snprintf(chargeLine_, sizeof(chargeLine_), "%u%%  %s",
                          bat.percent, bat.charging ? "CHARGING" : "BATTERY");
        } else if (showPinMv_.load(std::memory_order_relaxed)) {
            std::snprintf(chargeLine_, sizeof(chargeLine_), "%u%%  PIN %uMV",
                          bat.percent, bat.pinMillivolts);
        } else {
            std::snprintf(chargeLine_, sizeof(chargeLine_), "%u%%  CHG: N/A", bat.percent);
        }

        batteryFraction_ = std::clamp(static_cast<float>(bat.percent) / 100.0f, 0.0f, 1.0f);
        if (bat.percent > 50) {
            arcColorBe_ = board::rgb565Be(28, 232, 148);  // Emerald green
        } else if (bat.percent > 20) {
            arcColorBe_ = board::rgb565Be(255, 178, 32);  // Warm amber
        } else {
            arcColorBe_ = board::rgb565Be(255, 62, 52);   // Low-battery coral red
        }
    } else {
        std::snprintf(voltageLine_, sizeof(voltageLine_), "--.-- V");
        std::snprintf(chargeLine_, sizeof(chargeLine_), "BAT: UNKNOWN");
        batteryFraction_ = 0.0f;
        arcColorBe_ = board::rgb565Be(96, 112, 128);
    }

#if defined(CONFIG_BOARD_WAVESHARE_AMOLED_1_43)
    std::snprintf(boardLine_, sizeof(boardLine_), "BOARD  1.43 AMOLED");
#else
    std::snprintf(boardLine_, sizeof(boardLine_), "BOARD  1.75 AMOLED");
#endif

    const unsigned brightPct = (static_cast<unsigned>(telemetry_.brightness) * 100U + 127U) / 255U;
    std::snprintf(brightLine_, sizeof(brightLine_), "BRIGHT %u%%", brightPct);
    std::snprintf(touchLine_, sizeof(touchLine_), "TOUCH  %s",
                  telemetry_.touchLocked ? "LOCKED" : "ACTIVE");

    if (board::kBatLowCutoffEnabled) {
        std::snprintf(cutoffLine_, sizeof(cutoffLine_), "CUTOFF %u.%02u V",
                      board::kBatCutoffMv / 1000U, (board::kBatCutoffMv % 1000U) / 10U);
    } else {
        std::snprintf(cutoffLine_, sizeof(cutoffLine_), "CUTOFF PMIC HW");
    }

    std::snprintf(sramLine_, sizeof(sramLine_), "SRAM   %lu KB",
                  static_cast<unsigned long>(telemetry_.freeInternalKb));

    const unsigned hrs = (telemetry_.uptimeSec / 3600U) % 100U;
    const unsigned mins = (telemetry_.uptimeSec / 60U) % 60U;
    const unsigned secs = telemetry_.uptimeSec % 60U;
    std::snprintf(uptimeLine_, sizeof(uptimeLine_), "UPTIME %02u:%02u:%02u", hrs, mins, secs);
}

void StatsEffect::render(board::StripBuffer& strip) {
    // Pure black background (minimizes AMOLED power draw)
    std::memset(strip.pixels, 0,
                static_cast<size_t>(strip.width) * strip.height * sizeof(uint16_t));

    // 1. Outer circular battery gauge ring (radius 221..229 px, sweeps clockwise from 12 o'clock)
    constexpr int kCx = board::kDisplayCenterX;
    constexpr int kCy = board::kDisplayCenterY;
    constexpr int kOuterR = 229;
    constexpr int kInnerR = 221;
    constexpr int kOuterR2 = kOuterR * kOuterR;
    constexpr int kInnerR2 = kInnerR * kInnerR;
    const float fillAngle = batteryFraction_ * kTwoPi;

    for (uint16_t row = 0; row < strip.height; ++row) {
        const int ny = static_cast<int>(strip.yStart + row);
        const int dyN = ny - kCy;
        const int dyN2 = dyN * dyN;
        if (dyN2 > kOuterR2) {
            continue;
        }
        const int spanOut = static_cast<int>(std::sqrt(static_cast<float>(kOuterR2 - dyN2)));
        const int xL = std::max(0, kCx - spanOut);
        const int xR = std::min<int>(strip.width - 1, kCx + spanOut);
        const int spanIn = (dyN2 < kInnerR2)
                               ? static_cast<int>(std::sqrt(static_cast<float>(kInnerR2 - dyN2)))
                               : 0;
        const int inL = kCx - spanIn;
        const int inR = kCx + spanIn;
        uint16_t* line = strip.pixels + static_cast<size_t>(row) * strip.width;

        auto shadeArcPixel = [&](int nx) {
            int wx, wy;
            nativeToWearer(nx, ny, wx, wy);
            // Clockwise angle from wearer 12 o'clock (wx=cx, wy<cy): [0, 2*pi)
            float ang = std::atan2(static_cast<float>(wy - kCy),
                                   static_cast<float>(wx - kCx)) + kHalfPi;
            if (ang < 0.0f) {
                ang += kTwoPi;
            }
            line[nx] = (ang <= fillAngle) ? arcColorBe_ : arcTrackBe_;
        };

        if (spanIn == 0) {
            for (int nx = xL; nx <= xR; ++nx) {
                shadeArcPixel(nx);
            }
        } else {
            for (int nx = xL; nx < inL; ++nx) {
                shadeArcPixel(nx);
            }
            for (int nx = inR + 1; nx <= xR; ++nx) {
                shadeArcPixel(nx);
            }
        }
    }

    // 2. Crisp upright telemetry typography in wearer frame
    const uint16_t cHeader = board::rgb565Be(90, 175, 220);
    const uint16_t cWhite = board::rgb565Be(240, 248, 255);
    const uint16_t cSub = board::rgb565Be(155, 176, 198);
    const uint16_t cRule = board::rgb565Be(32, 48, 64);

    drawCenteredText(strip, kCx, 58, 2, "SYSTEM STATUS", cHeader);

    // Hero battery voltage + percentage/charging line
    drawCenteredText(strip, kCx, 102, 5, voltageLine_, cWhite);
    drawCenteredText(strip, kCx, 152, 2, chargeLine_, arcColorBe_);

    drawHorizontalRule(strip, 96, 370, 184, cRule);

    // Key hardware & runtime status rows
    drawCenteredText(strip, kCx, 202, 2, boardLine_, cSub);
    drawCenteredText(strip, kCx, 232, 2, brightLine_, cSub);
    drawCenteredText(strip, kCx, 262, 2, touchLine_,
                     telemetry_.touchLocked ? board::rgb565Be(255, 178, 32) : cSub);
    drawCenteredText(strip, kCx, 292, 2, cutoffLine_, cSub);
    drawCenteredText(strip, kCx, 322, 2, sramLine_, cSub);
    drawCenteredText(strip, kCx, 352, 2, uptimeLine_, cSub);
}

}  // namespace effects
