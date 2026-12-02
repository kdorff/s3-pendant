#pragma once

#include <cstdint>
#include "esp_err.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

namespace board {

// Pure black minimizes AMOLED power draw (pixels completely off).
inline constexpr uint16_t kColorBlack = 0x0000;

// Byte-swap 16-bit RGB565 value for big-endian QSPI wire order.
[[nodiscard]] constexpr uint16_t rgb565Swap(uint16_t c) noexcept {
    return static_cast<uint16_t>((c >> 8) | (c << 8));
}

// Pack 8-bit R, G, B directly into big-endian RGB565 ready for QSPI DMA transfer.
[[nodiscard]] constexpr uint16_t rgb565Be(uint8_t r, uint8_t g, uint8_t b) noexcept {
    const uint16_t native = static_cast<uint16_t>(
        ((static_cast<uint16_t>(r) & 0xF8U) << 8) |
        ((static_cast<uint16_t>(g) & 0xFCU) << 3) |
        (static_cast<uint16_t>(b) >> 3));
    return rgb565Swap(native);
}

// Horizontal strip slice backed by fast internal DMA-capable SRAM.
struct StripBuffer {
    uint16_t* pixels = nullptr;  // Big-endian RGB565 pixel buffer (width * height)
    uint16_t width = 0;          // Always kDisplayWidth (466)
    uint16_t yStart = 0;         // First scanline in [0, 466), always even
    uint16_t height = 0;         // Number of scanlines in this strip, always even
};

// Double-buffered QSPI DMA horizontal strip renderer (zero PSRAM framebuffer).
class Display {
public:
    Display() = default;
    ~Display();

    Display(const Display&) = delete;
    Display& operator=(const Display&) = delete;

    esp_err_t init();

    // AMOLED brightness via QSPI DCS command 0x51 (0 = off, 255 = max).
    esp_err_t setBrightness(uint8_t level);
    // Temporarily write DCS 0x51 without altering the stored user brightness level.
    esp_err_t setTransientBrightness(uint8_t level);
    uint8_t brightness() const { return brightness_; }

    // Cleanly power off AMOLED: DISPOFF (0x28), SLPIN (0x10), AMOLED_EN LOW + hold.
    void powerOff();

    // Acquire the next internal-SRAM strip buffer (CPU renders here while DMA sends the other).
    StripBuffer beginStrip(uint16_t yStart, uint16_t height);

    // Wait for any previous strip DMA to finish, then kick async DMA for `strip` and swap buffers.
    esp_err_t submitStrip(const StripBuffer& strip);

    // Wait until the final strip DMA of the frame has completed.
    void waitFrameDone();

    // Stream pure black across the entire 466x466 display.
    esp_err_t clearBlack();

    uint16_t width() const;
    uint16_t height() const;
    uint16_t maxStripLines() const;

private:
    static bool IRAM_ATTR onColorTransDone(esp_lcd_panel_io_handle_t panelIo,
                                           esp_lcd_panel_io_event_data_t* edata,
                                           void* userCtx);

    esp_lcd_panel_io_handle_t ioHandle_ = nullptr;
    esp_lcd_panel_handle_t panelHandle_ = nullptr;
    SemaphoreHandle_t dmaDoneSem_ = nullptr;
    uint16_t* stripBuf_[2] = {nullptr, nullptr};
    uint8_t activeBuf_ = 0;
    bool dmaInFlight_ = false;
    uint8_t brightness_ = 200;
};

}  // namespace board
