#pragma once

#include <cstdint>
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "sdkconfig.h"

namespace board {

// Common display geometry shared across 1.43" and 1.75" round AMOLED boards
inline constexpr uint16_t kDisplayWidth = 466;
inline constexpr uint16_t kDisplayHeight = 466;
inline constexpr uint16_t kDisplayCenterX = 233;
inline constexpr uint16_t kDisplayCenterY = 233;
inline constexpr uint16_t kDisplayRadius = 233;

// Native panel position of the wearer's 12 o'clock top indicator (18 px inset from rim)
#if defined(CONFIG_BOARD_ORIENT_USB_UP)
inline constexpr int kWearerTopIndicatorX = 18;
inline constexpr int kWearerTopIndicatorY = kDisplayCenterY;
#elif defined(CONFIG_BOARD_ORIENT_USB_DOWN)
inline constexpr int kWearerTopIndicatorX = kDisplayWidth - 18;
inline constexpr int kWearerTopIndicatorY = kDisplayCenterY;
#elif defined(CONFIG_BOARD_ORIENT_USB_RIGHT)
inline constexpr int kWearerTopIndicatorX = kDisplayCenterX;
inline constexpr int kWearerTopIndicatorY = kDisplayHeight - 18;
#else  // CONFIG_BOARD_ORIENT_USB_LEFT (native 0 deg)
inline constexpr int kWearerTopIndicatorX = kDisplayCenterX;
inline constexpr int kWearerTopIndicatorY = 18;
#endif

inline constexpr uint16_t kDisplayXOffset = CONFIG_BOARD_DISPLAY_X_OFFSET;
inline constexpr uint16_t kDisplayYOffset = CONFIG_BOARD_DISPLAY_Y_OFFSET;
inline constexpr uint32_t kDisplaySpiClockHz =
    static_cast<uint32_t>(CONFIG_BOARD_DISPLAY_SPI_CLOCK_MHZ) * 1000000U;
inline constexpr uint16_t kDisplayStripLines =
    (CONFIG_BOARD_DISPLAY_STRIP_LINES & ~1U);  // Enforce even alignment for SH8601/CO5300
static_assert(kDisplayStripLines >= 4 && (kDisplayStripLines % 2 == 0),
              "Display strip height must be even and >= 4 lines");

inline constexpr uint32_t kI2cFreqHz = CONFIG_BOARD_I2C_FREQ_HZ;
inline constexpr i2c_port_num_t kI2cPort = I2C_NUM_0;

#if defined(CONFIG_BOARD_BAT_LOW_CUTOFF_EN)
inline constexpr bool kBatLowCutoffEnabled = true;
inline constexpr uint16_t kBatCutoffMv = CONFIG_BOARD_BAT_CUTOFF_MV;
inline constexpr uint16_t kBatPresentMinMv = CONFIG_BOARD_BAT_PRESENT_MIN_MV;
inline constexpr uint32_t kBatSampleIntervalS = CONFIG_BOARD_BAT_SAMPLE_INTERVAL_S;
inline constexpr uint8_t kBatCutoffConsecutive = CONFIG_BOARD_BAT_CUTOFF_CONSECUTIVE;
#else
inline constexpr bool kBatLowCutoffEnabled = false;
inline constexpr uint16_t kBatCutoffMv = 3300;
inline constexpr uint16_t kBatPresentMinMv = 2200;
inline constexpr uint32_t kBatSampleIntervalS = 5;
inline constexpr uint8_t kBatCutoffConsecutive = 3;
#endif

#if defined(CONFIG_BOARD_WAVESHARE_AMOLED_1_43)

inline constexpr const char* kBoardName = "Waveshare ESP32-S3-Touch-AMOLED-1.43 (Non-C)";
inline constexpr bool kHasPmic = false;
inline constexpr bool kHasDualMic = false;

// QSPI AMOLED (SH8601 / CO5300)
inline constexpr spi_host_device_t kDisplaySpiHost = SPI2_HOST;
inline constexpr gpio_num_t kPinLcdCs = GPIO_NUM_9;
inline constexpr gpio_num_t kPinLcdSclk = GPIO_NUM_10;
inline constexpr gpio_num_t kPinLcdD0 = GPIO_NUM_11;
inline constexpr gpio_num_t kPinLcdD1 = GPIO_NUM_12;
inline constexpr gpio_num_t kPinLcdD2 = GPIO_NUM_13;
inline constexpr gpio_num_t kPinLcdD3 = GPIO_NUM_14;
inline constexpr gpio_num_t kPinLcdRst = GPIO_NUM_21;
inline constexpr gpio_num_t kPinAmoledEn = GPIO_NUM_42;  // Must be driven HIGH at init

// Shared I2C bus (FT3168/FT6146 touch + QMI8658 IMU + PCF85063 RTC)
inline constexpr gpio_num_t kPinI2cSda = GPIO_NUM_47;
inline constexpr gpio_num_t kPinI2cScl = GPIO_NUM_48;
inline constexpr uint8_t kI2cAddrTouch = 0x38;  // FT3168 / FT6146
inline constexpr uint8_t kI2cAddrImu = 0x6B;    // QMI8658
inline constexpr uint8_t kI2cAddrRtc = 0x51;    // PCF85063

// Power, Buttons & Storage
inline constexpr gpio_num_t kPinBatAdc = GPIO_NUM_4;
inline constexpr float kBatAdcDividerRatio =
    static_cast<float>(CONFIG_BOARD_BAT_DIVIDER_MILLI) / 1000.0f;
inline constexpr gpio_num_t kPinBootBtn = GPIO_NUM_0;  // Active LOW

// microSD (TF) slot (reserved, unused for now)
inline constexpr gpio_num_t kPinSdCs = GPIO_NUM_38;
inline constexpr gpio_num_t kPinSdMosi = GPIO_NUM_39;
inline constexpr gpio_num_t kPinSdMiso = GPIO_NUM_40;
inline constexpr gpio_num_t kPinSdSclk = GPIO_NUM_41;

#elif defined(CONFIG_BOARD_WAVESHARE_AMOLED_1_75)

inline constexpr const char* kBoardName = "Waveshare ESP32-S3-Touch-AMOLED-1.75";
inline constexpr bool kHasPmic = true;      // AXP2101
inline constexpr bool kHasDualMic = true;   // ES7210

// Placeholder pinout — update from final 1.75" board schematic when hardware arrives
inline constexpr spi_host_device_t kDisplaySpiHost = SPI2_HOST;
inline constexpr gpio_num_t kPinLcdCs = GPIO_NUM_12;
inline constexpr gpio_num_t kPinLcdSclk = GPIO_NUM_38;
inline constexpr gpio_num_t kPinLcdD0 = GPIO_NUM_4;
inline constexpr gpio_num_t kPinLcdD1 = GPIO_NUM_5;
inline constexpr gpio_num_t kPinLcdD2 = GPIO_NUM_6;
inline constexpr gpio_num_t kPinLcdD3 = GPIO_NUM_7;
inline constexpr gpio_num_t kPinLcdRst = GPIO_NUM_39;
inline constexpr gpio_num_t kPinAmoledEn = GPIO_NUM_NC;

inline constexpr gpio_num_t kPinI2cSda = GPIO_NUM_15;
inline constexpr gpio_num_t kPinI2cScl = GPIO_NUM_14;
inline constexpr uint8_t kI2cAddrTouch = 0x5A;  // CST9217
inline constexpr uint8_t kI2cAddrImu = 0x6B;    // QMI8658
inline constexpr uint8_t kI2cAddrPmic = 0x34;   // AXP2101
inline constexpr uint8_t kI2cAddrAudio = 0x40;  // ES7210

inline constexpr gpio_num_t kPinBatAdc = GPIO_NUM_NC;
inline constexpr float kBatAdcDividerRatio = 1.0f;
inline constexpr gpio_num_t kPinBootBtn = GPIO_NUM_0;

#else
#error "No target board selected in Kconfig"
#endif

}  // namespace board
