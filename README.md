# S3-Pendant

Native **ESP-IDF v5.5** C++20 firmware for a round **466×466 AMOLED wearable pendant** running high-FPS, interactive full-screen effects on pure black (`#000000`) backgrounds to minimize AMOLED battery draw.

## Features

- **High-FPS Strip Rendering (Zero PSRAM Framebuffer):** Streams 32-line horizontal strips from two fast internal DMA-capable SRAM buffers over 80 MHz QSPI (`esp_lcd`), rendering strip `N+1` while DMA transmits strip `N`.
- **Dual-Core Lock-Free Pipeline:**
  - **Core 0:** QSPI DMA strip rendering, FT3168 touch/swipe polling (~60 Hz), `BOOT` button state machine, and periodic battery voltage monitoring.
  - **Core 1:** `QMI8658` 6-axis IMU sampling and active effect physics simulation (~100–125 Hz), publishing immutable snapshots to Core 0 via a wait-free `TripleBuffer<T>`.
- **Thin Board Support Package (`board/`):** Clean Kconfig/BSP abstraction targeting multiple Waveshare ESP32-S3 round AMOLED boards from one codebase.
- **Included Effects (Swipe Left/Right to Switch):**
  1. **Fluid Sim** *(default)* — 2.5D circular double-density relaxation liquid simulation (240 particles, XSPH cohesion, accelerometer gravity/walk slosh, gyro Z swirl, finger stirring, half-res L1-cached metaball + specular LUT renderer, 5 palettes).
  2. **Living Eye** — Native 466×466 procedural polar-LUT fibrous iris eye with curved pure-black AMOLED blinking eyelids, natural saccades, upper-lid gaze tracking, dynamic pupil dilation, wet dual corneal catchlights, IMU startle glances, finger-tracking touch gaze, and 5 `BOOT`-cycled presets (Ocean Human, Dragon Amber slit, Cat Emerald slit, Cyber Cyan, Crimson Void).
  3. **Living Flame** — Metaball particle torch with 180 multi-size buoyant flame puffs, analytical curl-vortex turbulence, true 360° `QMI8658` candle buoyancy, gyro Z spiral whip, walk/shake stoking, finger ignition, 32 full-res rising embers, and 5 `BOOT`-cycled fire palettes (Campfire, Blue Plasma, Wildfire Emerald, Arcane Violet, Soul/Ghost Flame).
  4. **Shader Flame** — Procedural 3-octave domain-warped FBM noise flame running from a 4 KB L1-cached periodic noise table with fixed-point 360° IMU upright UV stepping, shake stoking, touch flare, and 5 `BOOT`-cycled fire palettes.
  5. **Status** — Upright system status watch face with circular battery gauge arc, battery voltage (`X.XX V`), percentage, charging state (when hardware-supported), brightness, touch lock, cutoff threshold, free internal SRAM, and uptime.
- **Software Power-Off & LiPo Protection (1.43" Board):**
  - 3-second `BOOT` hold cleanly shuts down the AMOLED (`DISPOFF` + `SLPIN` + `AMOLED_EN` low), puts the `QMI8658` into ~6–20 µA power-down mode, and enters ESP32-S3 Deep Sleep with `EXT0` wake on `BOOT` (or hardware `RST`).
  - Automatic `3.30 V` software low-battery cutoff via calibrated `BAT_ADC` (`GPIO 4`) with a wake-time boot guard to protect the LiPo cell.

## Target Hardware

### Primary (Supported): Waveshare ESP32-S3-Touch-AMOLED-1.43 (Non-C)
- **MCU:** ESP32-S3 (240 MHz dual-core, 16 MB QIO Flash, 8 MB OPI PSRAM)
- **Display:** 466×466 round QSPI AMOLED (`SH8601` / `CO5300`), `SPI2_HOST` @ 80 MHz
  - `CS`: GPIO 9, `SCLK`: GPIO 10, `D0–D3`: GPIO 11–14, `RST`: GPIO 21, `AMOLED_EN`: GPIO 42 (driven `HIGH` at init), brightness via QSPI DCS `0x51`, default X-offset `+6`
- **Shared I2C Bus:** `SDA`: GPIO 47, `SCL`: GPIO 48 @ 400 kHz
  - `0x38` — Capacitive Touch (`FT3168` / `FT6146`)
  - `0x6B` — 6-Axis IMU (`QMI8658`)
  - `0x51` — RTC (`PCF85063`, reserved)
- **Power & Input:** `BAT_ADC` on GPIO 4 (3:1 `200K/100K` divider default), `BOOT` button on GPIO 0 (active `LOW`)
- **microSD (reserved, unused):** `CS` 38, `MOSI` 39, `MISO` 40, `SCLK` 41

### Secondary (Upcoming BSP Hooks): Waveshare ESP32-S3-Touch-AMOLED-1.75
- Same ESP32-S3, 466×466 `CO5300` QSPI AMOLED, and `QMI8658` IMU
- Adds `CST9217` touch, `AXP2101` PMIC (charging status, fuel gauge, hardware power button), and `ES7210` dual-mic array (`sdkconfig.defaults.waveshare_1_75` + BSP stubs ready in `board/`).

## Controls (1.43" Board, USB-Down Orientation)

| Input | Action |
| :--- | :--- |
| **Swipe Left / Right** | Switch between effects (`Fluid Sim` → `Living Eye` → `Living Flame` → `Shader Flame` → `Status`) |
| **Swipe Down** | Cycle AMOLED brightness (`48 / 112 / 180 / 255`) |
| **Touch / Drag / Tap** | Stir water (`Fluid Sim`), track finger / tap-to-blink (`Living Eye`), or ignite & flare fire (`Living Flame`, `Shader Flame`) |
| **BOOT Short Press** | Cycle palettes/presets (`Fluid Sim`, `Living Eye`, `Living Flame`, `Shader Flame`) or toggle raw ADC pin mV (`Status`) |
| **BOOT Double Press** | Lock / unlock touchscreen (prevents accidental shirt touches; amber dot at 12 o'clock) |
| **BOOT 3-Second Hold** | Smooth dim countdown → Software Power-Off (Deep Sleep); press `BOOT` or `RST` to wake |

## Building & Flashing

### Prerequisites
- **ESP-IDF v5.5.x** (tested with v5.5.6; no Arduino, PlatformIO, or LVGL required)
- USB-C cable connected to the board's native USB Serial/JTAG port

### Quick Start
```bash
# 1. Activate ESP-IDF environment (required in each new shell session)
source ~/esp/esp-idf/export.sh

# 2. Build firmware (defaults to Waveshare 1.43" Non-C)
idf.py build

# 3. Flash and open serial monitor (logs FPS, Physics Hz, battery voltage, and free SRAM)
idf.py flash monitor
```

### Configuration (`idf.py menuconfig`)
Open **Pendant Board Support Package (BSP)** in `idf.py menuconfig` to customize:
- **Target Waveshare Board** (`1.43"` vs `1.75"`)
- **Pendant Wearing Orientation** (`USB Down` default, `USB Up`, `USB Left`, `USB Right`) — aligns swipes, `Living Eye` orientation, `Status` text/arc, touch-lock indicator, and specular light direction
- **Display Settings** — controller init profile (`Unified`, `SH8601`, `CO5300`), QSPI clock (`80 MHz` default; drop to `40 MHz` if needed), X/Y GRAM offset (`+6` default), DMA strip height (`32` lines)
- **Battery & Power Protection** — `BAT_ADC` divider multiplier (`3000` = `3.0×` default for `200K/100K`; set `2000` for `200K/200K`), cutoff voltage (`3300 mV`), sample interval (`5 s`)

To build with an explicit board defaults preset:
```bash
idf.py -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.waveshare_1_43" build
```

## Project Layout

```text
s3-pendant/
├── CMakeLists.txt
├── LICENSE                             # PolyForm Noncommercial License 1.0.0 (software)
├── LICENSE-MODELS.md                   # CC BY-NC-SA 4.0 notice (3D models / hardware)
├── README.md
├── sdkconfig.defaults                  # ESP32-S3 240MHz, 16MB QIO, 8MB OPI PSRAM, 1.43" defaults
├── board/                              # Thin Board Support Package (ESP-IDF component)
│   ├── Kconfig
│   ├── idf_component.yml               # espressif/esp_lcd_sh8601
│   ├── include/board/                  # Board, Display, I2cBus, Touch, Imu, Button, Power headers
│   └── src/                            # 1.43" drivers + 1.75" stubs
└── main/
    ├── core/                           # TripleBuffer, Effect interface, EffectManager
    ├── effects/                        # FluidEffect, EyeEffect, FireEffect, ShaderFlameEffect, StatsEffect
    └── main.cpp                        # Core 0 (render/touch/power) + Core 1 (IMU/physics) tasks
```

## References & Acknowledgments

This project builds on Espressif's native SDK/components and draws architectural inspiration from the following open-source projects and papers:

- **[ESP-IDF](https://github.com/espressif/esp-idf)** *(Apache-2.0)* — Espressif IoT Development Framework (`esp_lcd`, `i2c_master`, `adc_oneshot`, FreeRTOS, Deep Sleep).
- **[espressif/esp_lcd_sh8601](https://components.espressif.com/components/espressif/esp_lcd_sh8601)** *(Apache-2.0)* — Official `esp_lcd` QSPI panel driver for SH8601/CO5300 AMOLED controllers.
- **[V4C38/esp32-fluidbox](https://github.com/V4C38/esp32-fluidbox)** *(MIT)* — Inspiration for QSPI DMA strip rendering, double-density relaxation fluid dynamics, and Waveshare ESP32-S3 AMOLED + QMI8658 integration.
- **[omiya-bonsai/STOPWATCH-FluidBox](https://github.com/omiya-bonsai/STOPWATCH-FluidBox)** *(MIT)* — Inspiration for 466×466 circular cylindrical fluid boundary containment and dual-core triple-buffered snapshot rendering.
- **Clavet, Beaudoin & Poulin (2005)**, *Particle-based Viscoelastic Fluid Simulation* (Double-Density Relaxation) and **Macklin & Müller (2013)**, *Position Based Fluids* (XSPH velocity cohesion).
- **[Adafruit Uncanny Eyes](https://github.com/adafruit/Uncanny_Eyes)** *(MIT)* — Inspiration for polar iris lookup tables and upper-eyelid gaze tracking used in our procedural 466×466 `EyeEffect`.

## License

This repository uses a dual non-commercial licensing structure:

- **Firmware & Software (`board/`, `main/`, build files):** Licensed under the **[PolyForm Noncommercial License 1.0.0](LICENSE)** (`PolyForm-Noncommercial-1.0.0`).
  - `Required Notice: Copyright Kevin Dorff (https://github.com/kdorff/s3-pendant)`
- **3D Models, Enclosures, CAD & Artwork:** Licensed under **[Creative Commons Attribution-NonCommercial-ShareAlike 4.0 International](LICENSE-MODELS.md)** (`CC-BY-NC-SA-4.0`).
- **Third-Party Dependencies:** Built against ESP-IDF and `espressif/esp_lcd_sh8601` (both Apache-2.0), which remain under their respective licenses.

