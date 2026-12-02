#include "board/power.hpp"

#include <algorithm>
#include "board/board_config.hpp"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"

namespace board {

namespace {

constexpr const char* kTag = "board::power_adc";

struct AdcState {
    adc_oneshot_unit_handle_t unitHandle = nullptr;
    adc_cali_handle_t caliHandle = nullptr;
    adc_unit_t unit = ADC_UNIT_1;
    adc_channel_t channel = ADC_CHANNEL_3;
    bool calibrated = false;
};

}  // namespace

PowerMonitor::~PowerMonitor() {
    auto* state = static_cast<AdcState*>(impl_);
    if (!state) {
        return;
    }
    if (state->caliHandle) {
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
        adc_cali_delete_scheme_curve_fitting(state->caliHandle);
#endif
    }
    if (state->unitHandle) {
        adc_oneshot_del_unit(state->unitHandle);
    }
    delete state;
    impl_ = nullptr;
}

esp_err_t PowerMonitor::init(I2cBus& /*bus*/) {
    if (kPinBatAdc == GPIO_NUM_NC) {
        return ESP_OK;
    }

    auto* state = new AdcState();
    esp_err_t err = adc_oneshot_io_to_channel(kPinBatAdc, &state->unit, &state->channel);
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "GPIO %d is not a valid ADC channel: %s",
                 static_cast<int>(kPinBatAdc), esp_err_to_name(err));
        delete state;
        return err;
    }

    adc_oneshot_unit_init_cfg_t unitCfg = {};
    unitCfg.unit_id = state->unit;
    err = adc_oneshot_new_unit(&unitCfg, &state->unitHandle);
    if (err != ESP_OK) {
        delete state;
        return err;
    }

    adc_oneshot_chan_cfg_t chanCfg = {};
    chanCfg.atten = ADC_ATTEN_DB_12;
    chanCfg.bitwidth = ADC_BITWIDTH_DEFAULT;
    err = adc_oneshot_config_channel(state->unitHandle, state->channel, &chanCfg);
    if (err != ESP_OK) {
        adc_oneshot_del_unit(state->unitHandle);
        delete state;
        return err;
    }

#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    adc_cali_curve_fitting_config_t caliCfg = {};
    caliCfg.unit_id = state->unit;
    caliCfg.chan = state->channel;
    caliCfg.atten = ADC_ATTEN_DB_12;
    caliCfg.bitwidth = ADC_BITWIDTH_DEFAULT;
    if (adc_cali_create_scheme_curve_fitting(&caliCfg, &state->caliHandle) == ESP_OK) {
        state->calibrated = true;
    }
#endif

    impl_ = state;
    ESP_LOGI(kTag, "Battery ADC monitor ready on GPIO %d (unit=%d ch=%d cali=%d)",
             static_cast<int>(kPinBatAdc), static_cast<int>(state->unit),
             static_cast<int>(state->channel), state->calibrated ? 1 : 0);
    return ESP_OK;
}

BatteryStatus PowerMonitor::readBattery() {
    BatteryStatus status;
    auto* state = static_cast<AdcState*>(impl_);
    if (!state || !state->unitHandle) {
        return status;
    }

    int sumRaw = 0;
    constexpr int kSamples = 8;
    for (int i = 0; i < kSamples; ++i) {
        int raw = 0;
        if (adc_oneshot_read(state->unitHandle, state->channel, &raw) != ESP_OK) {
            return status;
        }
        sumRaw += raw;
    }
    const int avgRaw = sumRaw / kSamples;

    int pinMv = 0;
    if (state->calibrated && state->caliHandle) {
        adc_cali_raw_to_voltage(state->caliHandle, avgRaw, &pinMv);
    } else {
        // Fallback linear approximation at 12dB attenuation (~3.1V full-scale, 12-bit)
        pinMv = (avgRaw * 3100) / 4095;
    }

    const int batMv = static_cast<int>(static_cast<float>(pinMv) * kBatAdcDividerRatio + 0.5f);
    status.pinMillivolts = static_cast<uint16_t>(std::clamp(pinMv, 0, 5000));
    status.millivolts = static_cast<uint16_t>(std::clamp(batMv, 0, 5500));

    // LiPo voltage approximation (3.30V cutoff = 0%, 4.20V full = 100%)
    const int pct = ((batMv - 3300) * 100) / (4200 - 3300);
    status.percent = static_cast<uint8_t>(std::clamp(pct, 0, 100));
    status.charging = false;       // No charge-status pin wired on 1.43" board
    status.chargingKnown = false;
    status.valid = true;
    return status;
}

bool PowerMonitor::isBelowCutoff(const BatteryStatus& status) {
    if (!kBatLowCutoffEnabled || !status.valid) {
        return false;
    }
    return (status.millivolts >= kBatPresentMinMv) && (status.millivolts < kBatCutoffMv);
}

}  // namespace board
