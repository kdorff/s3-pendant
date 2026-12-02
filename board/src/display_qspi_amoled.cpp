#include "board/display.hpp"

#include <cstring>
#include "board/board_config.hpp"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_sh8601.h"
#include "esp_log.h"
#include "freertos/task.h"

namespace board {

namespace {

constexpr const char* kTag = "board::display";

constexpr uint8_t kParamSpiModeQspi[] = {0x80};
constexpr uint8_t kParamTearScanline[] = {0x01, 0xD1};
constexpr uint8_t kParamTeOn[] = {0x00};
constexpr uint8_t kParamCtrlDisp[] = {0x20};
constexpr uint8_t kParamBrightZero[] = {0x00};
constexpr uint8_t kParamBrightInit[] = {0xC8};
constexpr uint8_t kParamHbmMax[] = {0xFF};

#if defined(CONFIG_BOARD_DISPLAY_CTRL_SH8601)
constexpr sh8601_lcd_init_cmd_t kInitCmds[] = {
    {0x11, nullptr, 0, 120},                                    // Sleep Out
    {0x44, kParamTearScanline, sizeof(kParamTearScanline), 0},  // Set Tear Scanline
    {0x35, kParamTeOn, sizeof(kParamTeOn), 0},                  // TE On
    {0x53, kParamCtrlDisp, sizeof(kParamCtrlDisp), 10},         // Write CTRL Display
    {0x51, kParamBrightZero, sizeof(kParamBrightZero), 10},     // Brightness = 0
    {0x29, nullptr, 0, 20},                                     // Display On
    {0x51, kParamBrightInit, sizeof(kParamBrightInit), 0},      // Initial Brightness
};
#elif defined(CONFIG_BOARD_DISPLAY_CTRL_CO5300)
constexpr sh8601_lcd_init_cmd_t kInitCmds[] = {
    {0x11, nullptr, 0, 120},                                    // Sleep Out
    {0xC4, kParamSpiModeQspi, sizeof(kParamSpiModeQspi), 0},    // Enable QSPI interface
    {0x44, kParamTearScanline, sizeof(kParamTearScanline), 0},  // Set Tear Scanline
    {0x35, kParamTeOn, sizeof(kParamTeOn), 0},                  // TE On
    {0x53, kParamCtrlDisp, sizeof(kParamCtrlDisp), 10},         // Write CTRL Display
    {0x63, kParamHbmMax, sizeof(kParamHbmMax), 1},              // HBM Brightness
    {0x51, kParamBrightZero, sizeof(kParamBrightZero), 10},     // Brightness = 0
    {0x29, nullptr, 0, 20},                                     // Display On
    {0x51, kParamBrightInit, sizeof(kParamBrightInit), 0},      // Initial Brightness
};
#else
// Unified init compatible with both SH8601 and CO5300 batches of Waveshare 1.43" AMOLED
constexpr sh8601_lcd_init_cmd_t kInitCmds[] = {
    {0x11, nullptr, 0, 120},                                    // Sleep Out
    {0xC4, kParamSpiModeQspi, sizeof(kParamSpiModeQspi), 0},    // QSPI mode enable
    {0x44, kParamTearScanline, sizeof(kParamTearScanline), 0},  // Set Tear Scanline
    {0x35, kParamTeOn, sizeof(kParamTeOn), 0},                  // TE On
    {0x53, kParamCtrlDisp, sizeof(kParamCtrlDisp), 10},         // Write CTRL Display
    {0x63, kParamHbmMax, sizeof(kParamHbmMax), 1},              // HBM Brightness (CO5300)
    {0x51, kParamBrightZero, sizeof(kParamBrightZero), 10},     // Brightness = 0
    {0x29, nullptr, 0, 20},                                     // Display On
    {0x51, kParamBrightInit, sizeof(kParamBrightInit), 0},      // Initial Brightness
};
#endif

constexpr int makeQspiCmd(uint8_t dcsCmd) {
    return (0x02 << 24) | (static_cast<int>(dcsCmd) << 8);
}

}  // namespace

Display::~Display() {
    waitFrameDone();
    for (auto*& buf : stripBuf_) {
        if (buf) {
            heap_caps_free(buf);
            buf = nullptr;
        }
    }
    if (panelHandle_) {
        esp_lcd_panel_del(panelHandle_);
        panelHandle_ = nullptr;
    }
    if (ioHandle_) {
        esp_lcd_panel_io_del(ioHandle_);
        ioHandle_ = nullptr;
    }
    if (dmaDoneSem_) {
        vSemaphoreDelete(dmaDoneSem_);
        dmaDoneSem_ = nullptr;
    }
}

bool IRAM_ATTR Display::onColorTransDone(esp_lcd_panel_io_handle_t /*panelIo*/,
                                         esp_lcd_panel_io_event_data_t* /*edata*/,
                                         void* userCtx) {
    auto* self = static_cast<Display*>(userCtx);
    BaseType_t highTaskWoken = pdFALSE;
    if (self && self->dmaDoneSem_) {
        xSemaphoreGiveFromISR(self->dmaDoneSem_, &highTaskWoken);
    }
    return highTaskWoken == pdTRUE;
}

esp_err_t Display::init() {
    if (panelHandle_) {
        return ESP_OK;
    }

    // 1. Power on AMOLED rail (GPIO 42 MUST be driven HIGH on Waveshare 1.43" or panel stays dark)
    if (kPinAmoledEn != GPIO_NUM_NC) {
        // Release deep-sleep hold if waking from software power-off
        gpio_hold_dis(kPinAmoledEn);
        gpio_config_t enCfg = {};
        enCfg.pin_bit_mask = (1ULL << static_cast<uint32_t>(kPinAmoledEn));
        enCfg.mode = GPIO_MODE_OUTPUT;
        enCfg.pull_up_en = GPIO_PULLUP_DISABLE;
        enCfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
        enCfg.intr_type = GPIO_INTR_DISABLE;
        esp_err_t err = gpio_config(&enCfg);
        if (err != ESP_OK) {
            return err;
        }
        gpio_set_level(kPinAmoledEn, 1);
        vTaskDelay(pdMS_TO_TICKS(25));
    }

    dmaDoneSem_ = xSemaphoreCreateBinary();
    if (!dmaDoneSem_) {
        return ESP_ERR_NO_MEM;
    }

    // 2. Allocate two horizontal strip buffers strictly in internal DMA-capable SRAM (no PSRAM FB)
    const size_t stripBytes =
        static_cast<size_t>(kDisplayWidth) * kDisplayStripLines * sizeof(uint16_t);
    for (int i = 0; i < 2; ++i) {
        stripBuf_[i] = static_cast<uint16_t*>(
            heap_caps_malloc(stripBytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
        if (!stripBuf_[i]) {
            ESP_LOGE(kTag, "Failed to allocate internal DMA strip buffer %d (%u B)",
                     i, static_cast<unsigned>(stripBytes));
            return ESP_ERR_NO_MEM;
        }
        std::memset(stripBuf_[i], 0, stripBytes);
    }

    // 3. Initialize SPI2 QSPI bus
    spi_bus_config_t busCfg = {};
    busCfg.sclk_io_num = kPinLcdSclk;
    busCfg.data0_io_num = kPinLcdD0;
    busCfg.data1_io_num = kPinLcdD1;
    busCfg.data2_io_num = kPinLcdD2;
    busCfg.data3_io_num = kPinLcdD3;
    busCfg.max_transfer_sz = static_cast<int>(stripBytes + 64);

    esp_err_t err = spi_bus_initialize(kDisplaySpiHost, &busCfg, SPI_DMA_CH_AUTO);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "spi_bus_initialize failed: %s", esp_err_to_name(err));
        return err;
    }

    // 4. Attach QSPI panel IO with async DMA completion callback
    esp_lcd_panel_io_spi_config_t ioCfg = {};
    ioCfg.cs_gpio_num = kPinLcdCs;
    ioCfg.dc_gpio_num = -1;
    ioCfg.spi_mode = 0;
    ioCfg.pclk_hz = kDisplaySpiClockHz;
    ioCfg.trans_queue_depth = 10;
    ioCfg.on_color_trans_done = &Display::onColorTransDone;
    ioCfg.user_ctx = this;
    ioCfg.lcd_cmd_bits = 32;
    ioCfg.lcd_param_bits = 8;
    ioCfg.flags.quad_mode = 1;

    err = esp_lcd_new_panel_io_spi(
        static_cast<esp_lcd_spi_bus_handle_t>(kDisplaySpiHost), &ioCfg, &ioHandle_);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "esp_lcd_new_panel_io_spi failed: %s", esp_err_to_name(err));
        return err;
    }

    // 5. Create SH8601/CO5300 panel driver
    sh8601_vendor_config_t vendorCfg = {};
    vendorCfg.init_cmds = kInitCmds;
    vendorCfg.init_cmds_size = sizeof(kInitCmds) / sizeof(kInitCmds[0]);
    vendorCfg.flags.use_qspi_interface = 1;

    esp_lcd_panel_dev_config_t panelCfg = {};
    panelCfg.reset_gpio_num = kPinLcdRst;
    panelCfg.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
    panelCfg.bits_per_pixel = 16;
    panelCfg.vendor_config = &vendorCfg;

    err = esp_lcd_new_panel_sh8601(ioHandle_, &panelCfg, &panelHandle_);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "esp_lcd_new_panel_sh8601 failed: %s", esp_err_to_name(err));
        return err;
    }

    ESP_ERROR_CHECK(esp_lcd_panel_reset(panelHandle_));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panelHandle_));
    ESP_ERROR_CHECK(esp_lcd_panel_set_gap(panelHandle_, kDisplayXOffset, kDisplayYOffset));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panelHandle_, true));

    // Clear panel to pure black before setting visible brightness
    clearBlack();
    setBrightness(brightness_);

    ESP_LOGI(kTag, "AMOLED %ux%u QSPI @ %lu MHz ready (x_gap=%u, strip=%u lines, %u B x2 SRAM)",
             kDisplayWidth, kDisplayHeight,
             static_cast<unsigned long>(kDisplaySpiClockHz / 1000000U),
             kDisplayXOffset, kDisplayStripLines, static_cast<unsigned>(stripBytes));
    return ESP_OK;
}

esp_err_t Display::setBrightness(uint8_t level) {
    if (!ioHandle_) {
        return ESP_ERR_INVALID_STATE;
    }
    waitFrameDone();
    brightness_ = level;
    return esp_lcd_panel_io_tx_param(ioHandle_, makeQspiCmd(0x51), &brightness_, 1);
}

esp_err_t Display::setTransientBrightness(uint8_t level) {
    if (!ioHandle_) {
        return ESP_ERR_INVALID_STATE;
    }
    waitFrameDone();
    return esp_lcd_panel_io_tx_param(ioHandle_, makeQspiCmd(0x51), &level, 1);
}

void Display::powerOff() {
    waitFrameDone();

    if (ioHandle_) {
        const uint8_t zero = 0x00;
        esp_lcd_panel_io_tx_param(ioHandle_, makeQspiCmd(0x51), &zero, 1);
    }
    if (panelHandle_) {
        // DISPOFF (0x28)
        esp_lcd_panel_disp_on_off(panelHandle_, false);
    }
    if (ioHandle_) {
        // SLPIN (0x10)
        esp_lcd_panel_io_tx_param(ioHandle_, makeQspiCmd(0x10), nullptr, 0);
        vTaskDelay(pdMS_TO_TICKS(20));
    }

    if (panelHandle_) {
        esp_lcd_panel_del(panelHandle_);
        panelHandle_ = nullptr;
    }
    if (ioHandle_) {
        esp_lcd_panel_io_del(ioHandle_);
        ioHandle_ = nullptr;
    }
    spi_bus_free(kDisplaySpiHost);

    // Cut power to AMOLED rail and hold LOW through deep sleep
    if (kPinAmoledEn != GPIO_NUM_NC) {
        gpio_set_level(kPinAmoledEn, 0);
        gpio_hold_en(kPinAmoledEn);
    }

    // Float QSPI & RST lines so they cannot back-power the unpowered panel
    const gpio_num_t lcdPins[] = {
        kPinLcdCs, kPinLcdSclk, kPinLcdD0, kPinLcdD1, kPinLcdD2, kPinLcdD3, kPinLcdRst
    };
    for (gpio_num_t pin : lcdPins) {
        if (pin != GPIO_NUM_NC) {
            gpio_reset_pin(pin);
        }
    }

    ESP_LOGI(kTag, "AMOLED powered off (DISPOFF + SLPIN + AMOLED_EN LOW)");
}

StripBuffer Display::beginStrip(uint16_t yStart, uint16_t height) {
    StripBuffer strip;
    strip.pixels = stripBuf_[activeBuf_];
    strip.width = kDisplayWidth;
    strip.yStart = yStart;
    strip.height = height;
    return strip;
}

esp_err_t Display::submitStrip(const StripBuffer& strip) {
    if (!panelHandle_ || !strip.pixels || strip.height == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    // Ensure previous DMA strip finished before queueing next transfer
    if (dmaInFlight_) {
        xSemaphoreTake(dmaDoneSem_, portMAX_DELAY);
        dmaInFlight_ = false;
    }

    esp_err_t err = esp_lcd_panel_draw_bitmap(
        panelHandle_,
        0,
        strip.yStart,
        strip.width,
        strip.yStart + strip.height,
        strip.pixels);

    if (err == ESP_OK) {
        dmaInFlight_ = true;
        activeBuf_ ^= 1U;
    }
    return err;
}

void Display::waitFrameDone() {
    if (dmaInFlight_ && dmaDoneSem_) {
        xSemaphoreTake(dmaDoneSem_, portMAX_DELAY);
        dmaInFlight_ = false;
    }
}

esp_err_t Display::clearBlack() {
    for (uint16_t y = 0; y < kDisplayHeight; y += kDisplayStripLines) {
        const uint16_t h = (y + kDisplayStripLines <= kDisplayHeight)
                               ? kDisplayStripLines
                               : static_cast<uint16_t>(kDisplayHeight - y);
        StripBuffer strip = beginStrip(y, h);
        std::memset(strip.pixels, 0,
                    static_cast<size_t>(strip.width) * strip.height * sizeof(uint16_t));
        esp_err_t err = submitStrip(strip);
        if (err != ESP_OK) {
            return err;
        }
    }
    waitFrameDone();
    return ESP_OK;
}

uint16_t Display::width() const { return kDisplayWidth; }
uint16_t Display::height() const { return kDisplayHeight; }
uint16_t Display::maxStripLines() const { return kDisplayStripLines; }

}  // namespace board
