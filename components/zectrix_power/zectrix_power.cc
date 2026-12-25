#include "zectrix_power.h"

#include <algorithm>
#include <atomic>
#include <new>

#include "driver/rtc_io.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace zectrix::power {

namespace {

constexpr char kTag[] = "zectrix_power";
constexpr adc_channel_t kBatteryAdcChannel = ADC_CHANNEL_3;

std::atomic<int> g_i2c_rail_refcount{0};

void SetAudioI2cRail(bool on) {
    gpio_hold_dis(kPinAudioI2cRail);
    gpio_set_level(kPinAudioI2cRail, on ? 1 : 0);
    if (!on) {
        gpio_hold_en(kPinAudioI2cRail);
    }
}

}  // namespace

}  // namespace zectrix::power

extern "C" void BoardI2cForcePowerOn() {
    gpio_hold_dis(zectrix::power::kPinAudioI2cRail);
    gpio_set_level(zectrix::power::kPinAudioI2cRail, 1);
}

namespace zectrix::power {

I2cPowerGuard::I2cPowerGuard() {
    if (g_i2c_rail_refcount.fetch_add(1, std::memory_order_acq_rel) == 0) {
        SetAudioI2cRail(true);
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

I2cPowerGuard::~I2cPowerGuard() {
    if (g_i2c_rail_refcount.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        SetAudioI2cRail(false);
    }
}

ZectrixPower::ZectrixPower() = default;

ZectrixPower::~ZectrixPower() {
    rtc_.reset();
    if (i2c_bus_ != nullptr) {
        i2c_del_master_bus(i2c_bus_);
        i2c_bus_ = nullptr;
    }
    if (adc_cali_ != nullptr) {
        adc_cali_delete_scheme_curve_fitting(adc_cali_);
        adc_cali_ = nullptr;
    }
    if (adc_handle_ != nullptr) {
        adc_oneshot_del_unit(adc_handle_);
        adc_handle_ = nullptr;
    }
}

esp_err_t ZectrixPower::Init() {
    esp_err_t err = InitGpio();
    if (err != ESP_OK) {
        return err;
    }
    InitBatteryAdc();
    err = InitI2cAndRtc();
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "I2C/RTC init warning: %s", esp_err_to_name(err));
    }
    return ESP_OK;
}

esp_err_t ZectrixPower::InitGpio() {
    // Release any deep-sleep GPIO holds first so we can reconfigure pins cleanly.
    gpio_deep_sleep_hold_dis();
    rtc_gpio_deinit(kPinRtcInt);
    rtc_gpio_deinit(kPinButtonOk);
    rtc_gpio_deinit(kPinButtonDown);
    gpio_hold_dis(kPinVbatLatch);
    gpio_hold_dis(kPinAudioI2cRail);
    gpio_hold_dis(kPinNfcPower);
    gpio_hold_dis(kPinPowerLed);

    // Assert VBAT latch immediately so battery power stays on.
    gpio_set_level(kPinVbatLatch, 1);
    gpio_set_level(kPinNfcPower, 0);
    gpio_set_level(kPinAudioI2cRail, 0);
    gpio_set_level(kPinPowerLed, 1);  // active low -> LED off

    gpio_config_t outputs = {};
    outputs.pin_bit_mask = (1ULL << kPinVbatLatch) |
                           (1ULL << kPinAudioI2cRail) |
                           (1ULL << kPinNfcPower) |
                           (1ULL << kPinPowerLed);
    outputs.mode = GPIO_MODE_OUTPUT;
    outputs.pull_up_en = GPIO_PULLUP_DISABLE;
    outputs.pull_down_en = GPIO_PULLDOWN_DISABLE;
    outputs.intr_type = GPIO_INTR_DISABLE;
    esp_err_t err = gpio_config(&outputs);
    if (err != ESP_OK) {
        return err;
    }

    gpio_set_level(kPinVbatLatch, 1);
    gpio_hold_en(kPinVbatLatch);
    gpio_set_level(kPinNfcPower, 0);
    gpio_hold_en(kPinNfcPower);
    gpio_set_level(kPinAudioI2cRail, 0);
    gpio_set_level(kPinPowerLed, 1);

    // Buttons (active low with pull-up)
    gpio_config_t buttons = {};
    buttons.pin_bit_mask = (1ULL << kPinButtonOk) |
                           (1ULL << kPinButtonUp) |
                           (1ULL << kPinButtonDown);
    buttons.mode = GPIO_MODE_INPUT;
    buttons.pull_up_en = GPIO_PULLUP_ENABLE;
    buttons.pull_down_en = GPIO_PULLDOWN_DISABLE;
    buttons.intr_type = GPIO_INTR_DISABLE;
    err = gpio_config(&buttons);
    if (err != ESP_OK) {
        return err;
    }

    // Charger status inputs (external pulls)
    gpio_config_t charger = {};
    charger.pin_bit_mask = (1ULL << kPinChargeDetect) | (1ULL << kPinChargeFull);
    charger.mode = GPIO_MODE_INPUT;
    charger.pull_up_en = GPIO_PULLUP_DISABLE;
    charger.pull_down_en = GPIO_PULLDOWN_DISABLE;
    charger.intr_type = GPIO_INTR_DISABLE;
    return gpio_config(&charger);
}

void ZectrixPower::InitBatteryAdc() {
    adc_oneshot_unit_init_cfg_t unit_config = {};
    unit_config.unit_id = ADC_UNIT_1;
    if (adc_oneshot_new_unit(&unit_config, &adc_handle_) != ESP_OK) {
        adc_handle_ = nullptr;
        return;
    }

    adc_oneshot_chan_cfg_t channel_config = {};
    channel_config.atten = ADC_ATTEN_DB_12;
    channel_config.bitwidth = ADC_BITWIDTH_12;
    if (adc_oneshot_config_channel(adc_handle_, kBatteryAdcChannel, &channel_config) != ESP_OK) {
        return;
    }

    adc_cali_curve_fitting_config_t cal_cfg = {};
    cal_cfg.unit_id = ADC_UNIT_1;
    cal_cfg.atten = ADC_ATTEN_DB_12;
    cal_cfg.bitwidth = ADC_BITWIDTH_12;
    if (adc_cali_create_scheme_curve_fitting(&cal_cfg, &adc_cali_) != ESP_OK) {
        adc_cali_ = nullptr;
    }
}

esp_err_t ZectrixPower::InitI2cAndRtc() {
    I2cPowerGuard rail;

    i2c_master_bus_config_t config = {};
    config.i2c_port = I2C_NUM_0;
    config.sda_io_num = kPinI2cSda;
    config.scl_io_num = kPinI2cScl;
    config.clk_source = I2C_CLK_SRC_DEFAULT;
    config.glitch_ignore_cnt = 7;
    config.intr_priority = 0;
    config.trans_queue_depth = 0;
    config.flags.enable_internal_pullup = 1;
    esp_err_t err = i2c_new_master_bus(&config, &i2c_bus_);
    if (err != ESP_OK) {
        return err;
    }

    if (i2c_master_probe(i2c_bus_, kRtcI2cAddr, 200) != ESP_OK) {
        ESP_LOGW(kTag, "PCF8563 RTC not detected at 0x%02X", kRtcI2cAddr);
        return ESP_ERR_NOT_FOUND;
    }

    rtc_ = std::make_unique<RtcPcf8563>(i2c_bus_, kRtcI2cAddr);
    if (!rtc_->Init(kPinRtcInt)) {
        ESP_LOGW(kTag, "PCF8563 Init failed");
        rtc_.reset();
        return ESP_FAIL;
    }
    rtc_->StopCountdownTimer();
    rtc_->ClearTimerFlag();
    rtc_->DisableAlarm();
    rtc_->ClearAlarmFlag();
    return ESP_OK;
}

bool ZectrixPower::ReadBattery(uint16_t* out_mv, uint8_t* out_pct) {
    if (out_mv == nullptr || out_pct == nullptr ||
        adc_handle_ == nullptr || adc_cali_ == nullptr) {
        return false;
    }
    int sum = 0;
    for (int i = 0; i < 10; ++i) {
        int raw = 0;
        int pin_mv = 0;
        if (adc_oneshot_read(adc_handle_, kBatteryAdcChannel, &raw) != ESP_OK ||
            adc_cali_raw_to_voltage(adc_cali_, raw, &pin_mv) != ESP_OK) {
            return false;
        }
        sum += pin_mv * 2;
    }
    const int avg_mv = sum / 10;
    const int pct = (-avg_mv * avg_mv + 9016 * avg_mv - 19189000) / 10000;
    *out_mv = static_cast<uint16_t>(std::max(0, avg_mv));
    *out_pct = static_cast<uint8_t>(std::clamp(pct, 0, 100));
    return avg_mv > 0;
}

PowerSnapshot ZectrixPower::ReadPowerSnapshot() {
    PowerSnapshot snap;
    snap.battery_valid = ReadBattery(&snap.battery_mv, &snap.battery_pct);
    const bool charge_low = gpio_get_level(kPinChargeDetect) == 0;
    const bool full_high = gpio_get_level(kPinChargeFull) == 1;
    snap.charging = charge_low && !full_high;
    snap.charge_full = full_high && !charge_low;
    snap.usb_present = charge_low || full_high;
    return snap;
}

void ZectrixPower::SetPowerLed(bool on) {
    gpio_hold_dis(kPinPowerLed);
    gpio_set_level(kPinPowerLed, on ? 0 : 1);
    if (!on) {
        gpio_hold_en(kPinPowerLed);
    }
}

bool ZectrixPower::IsOkButtonPressed() const {
    return gpio_get_level(kPinButtonOk) == 0;
}

bool ZectrixPower::IsUpButtonPressed() const {
    return gpio_get_level(kPinButtonUp) == 0;
}

bool ZectrixPower::IsDownButtonPressed() const {
    return gpio_get_level(kPinButtonDown) == 0;
}

WakeButton ZectrixPower::GetExt1WakeButton() const {
    const uint64_t status = esp_sleep_get_ext1_wakeup_status();
    if ((status & (1ULL << kPinButtonDown)) != 0) {
        return WakeButton::kDown;
    }
    if ((status & (1ULL << kPinButtonOk)) != 0) {
        return WakeButton::kOk;
    }
    return WakeButton::kNone;
}

bool ZectrixPower::WaitOkButtonHeldMs(uint32_t hold_ms) const {
    if (!IsOkButtonPressed()) {
        return false;
    }
    const int64_t start = esp_timer_get_time();
    while (IsOkButtonPressed()) {
        if ((esp_timer_get_time() - start) >= static_cast<int64_t>(hold_ms) * 1000LL) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return false;
}

OkButtonAction ZectrixPower::ClassifyOkButtonWake(uint32_t boot_elapsed_ms) {
    if (!IsOkButtonPressed()) {
        // Button was already released before app_main checked it -> short press.
        return OkButtonAction::kShortPress;
    }

    const int64_t start_us = esp_timer_get_time();
    bool led_medium_shown = false;
    while (IsOkButtonPressed()) {
        const uint32_t held_ms =
            boot_elapsed_ms + static_cast<uint32_t>((esp_timer_get_time() - start_us) / 1000LL);
        if (held_ms >= 3000) {
            // Fast 3x blink confirms OTA threshold reached.
            for (int i = 0; i < 3; ++i) {
                SetPowerLed(false);
                vTaskDelay(pdMS_TO_TICKS(45));
                SetPowerLed(true);
                vTaskDelay(pdMS_TO_TICKS(45));
            }
            SetPowerLed(false);
            return OkButtonAction::kLongHold;
        }
        if (held_ms >= 1000 && !led_medium_shown) {
            SetPowerLed(true);
            led_medium_shown = true;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }

    SetPowerLed(false);
    const uint32_t total_ms =
        boot_elapsed_ms + static_cast<uint32_t>((esp_timer_get_time() - start_us) / 1000LL);
    return total_ms >= 1000 ? OkButtonAction::kMediumHold : OkButtonAction::kShortPress;
}

DownButtonAction ZectrixPower::ClassifyDownButtonWake(uint32_t boot_elapsed_ms) {
    if (!IsDownButtonPressed()) {
        return DownButtonAction::kShortPress;
    }

    const int64_t start_us = esp_timer_get_time();
    bool led_shown = false;
    while (IsDownButtonPressed()) {
        const uint32_t held_ms =
            boot_elapsed_ms + static_cast<uint32_t>((esp_timer_get_time() - start_us) / 1000LL);
        if (held_ms >= 2000) {
            // Fast 2x blink confirms Away Mode threshold reached.
            for (int i = 0; i < 2; ++i) {
                SetPowerLed(false);
                vTaskDelay(pdMS_TO_TICKS(45));
                SetPowerLed(true);
                vTaskDelay(pdMS_TO_TICKS(45));
            }
            SetPowerLed(false);
            return DownButtonAction::kLongHold;
        }
        if (held_ms >= 1000 && !led_shown) {
            SetPowerLed(true);
            led_shown = true;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }

    SetPowerLed(false);
    return DownButtonAction::kShortPress;
}

bool ZectrixPower::ReadRtcTime(tm& out_local_tm) {
    if (!rtc_) {
        return false;
    }
    I2cPowerGuard rail;
    return rtc_->GetTime(out_local_tm);
}

bool ZectrixPower::WriteRtcTime(const tm& local_tm) {
    if (!rtc_) {
        return false;
    }
    I2cPowerGuard rail;
    return rtc_->SetTime(local_tm);
}

void ZectrixPower::ClearRtcInterrupts() {
    if (!rtc_) {
        return;
    }
    I2cPowerGuard rail;
    rtc_->StopCountdownTimer();
    rtc_->ClearTimerFlag();
    rtc_->DisableAlarm();
    rtc_->ClearAlarmFlag();
}

void ZectrixPower::EnterDeepSleep(uint32_t sleep_seconds,
                                  bool use_rtc_alarm,
                                  const tm* alarm_tm) {
    const uint32_t clamped_sec = std::max<uint32_t>(5, sleep_seconds);
    bool rtc_armed = false;

    if (rtc_) {
        I2cPowerGuard rail;
        rtc_->StopCountdownTimer();
        rtc_->ClearTimerFlag();
        rtc_->DisableAlarm();
        rtc_->ClearAlarmFlag();

        if (!use_rtc_alarm && clamped_sec <= 255) {
            rtc_armed = rtc_->StartCountdownTimer(static_cast<uint8_t>(clamped_sec));
        } else if (use_rtc_alarm && alarm_tm != nullptr) {
            rtc_armed = rtc_->SetAlarm(*alarm_tm);
        }
    }

    // Lock low-leakage sleep state on all controlled power rails.
    SetPowerLed(false);
    gpio_hold_dis(kPinAudioI2cRail);
    gpio_set_level(kPinAudioI2cRail, 0);
    gpio_hold_en(kPinAudioI2cRail);

    gpio_hold_dis(kPinNfcPower);
    gpio_set_level(kPinNfcPower, 0);
    gpio_hold_en(kPinNfcPower);

    gpio_hold_dis(kPinVbatLatch);
    gpio_set_level(kPinVbatLatch, 1);
    gpio_hold_en(kPinVbatLatch);

    gpio_deep_sleep_hold_en();
    vTaskDelay(pdMS_TO_TICKS(5));

    // Configure RTC-domain pull-ups so inputs do not float LOW during deep sleep.
    rtc_gpio_init(kPinRtcInt);
    rtc_gpio_set_direction(kPinRtcInt, RTC_GPIO_MODE_INPUT_ONLY);
    rtc_gpio_pullup_en(kPinRtcInt);
    rtc_gpio_pulldown_dis(kPinRtcInt);

    rtc_gpio_init(kPinButtonOk);
    rtc_gpio_set_direction(kPinButtonOk, RTC_GPIO_MODE_INPUT_ONLY);
    rtc_gpio_pullup_en(kPinButtonOk);
    rtc_gpio_pulldown_dis(kPinButtonOk);

    rtc_gpio_init(kPinButtonDown);
    rtc_gpio_set_direction(kPinButtonDown, RTC_GPIO_MODE_INPUT_ONLY);
    rtc_gpio_pullup_en(kPinButtonDown);
    rtc_gpio_pulldown_dis(kPinButtonDown);
    vTaskDelay(pdMS_TO_TICKS(2));

    const int rtc_int_lvl = rtc_gpio_get_level(kPinRtcInt);
    const int btn_ok_lvl = rtc_gpio_get_level(kPinButtonOk);
    const int btn_down_lvl = rtc_gpio_get_level(kPinButtonDown);
    const bool ext0_enabled = rtc_armed && (rtc_int_lvl == 1);

    if (ext0_enabled) {
        esp_sleep_enable_ext0_wakeup(kPinRtcInt, 0);
    }
    uint64_t ext1_mask = 0;
    if (btn_ok_lvl == 1) {
        ext1_mask |= (1ULL << kPinButtonOk);
    }
    if (btn_down_lvl == 1) {
        ext1_mask |= (1ULL << kPinButtonDown);
    }
    if (ext1_mask != 0) {
        esp_sleep_enable_ext1_wakeup_io(ext1_mask, ESP_EXT1_WAKEUP_ANY_LOW);
    }

    // Failsafe timer backup (+5s if RTC INT is armed so PCF8563 normally wins).
    const uint64_t timer_sec = ext0_enabled ? (clamped_sec + 5) : clamped_sec;
    esp_sleep_enable_timer_wakeup(timer_sec * 1000000ULL);

    ESP_LOGI(kTag, "entering deep sleep for %us (rtc_armed=%d ext0=%d rtc_int=%d btn_ok=%d btn_down=%d)",
             static_cast<unsigned>(clamped_sec), rtc_armed ? 1 : 0,
             ext0_enabled ? 1 : 0, rtc_int_lvl, btn_ok_lvl, btn_down_lvl);
    vTaskDelay(pdMS_TO_TICKS(20));
    esp_deep_sleep_start();
}

void ZectrixPower::EnterAwaySleep() {
    if (rtc_) {
        I2cPowerGuard rail;
        rtc_->StopCountdownTimer();
        rtc_->ClearTimerFlag();
        rtc_->DisableAlarm();
        rtc_->ClearAlarmFlag();
    }

    // Lock low-leakage sleep state on all controlled power rails.
    SetPowerLed(false);
    gpio_hold_dis(kPinAudioI2cRail);
    gpio_set_level(kPinAudioI2cRail, 0);
    gpio_hold_en(kPinAudioI2cRail);

    gpio_hold_dis(kPinNfcPower);
    gpio_set_level(kPinNfcPower, 0);
    gpio_hold_en(kPinNfcPower);

    gpio_hold_dis(kPinVbatLatch);
    gpio_set_level(kPinVbatLatch, 1);
    gpio_hold_en(kPinVbatLatch);

    gpio_deep_sleep_hold_en();
    vTaskDelay(pdMS_TO_TICKS(5));

    // Wait briefly if OK happens to be held down before arming ANY_LOW wake.
    while (IsOkButtonPressed()) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }

    // Configure RTC-domain pull-ups so inputs do not float LOW during deep sleep.
    rtc_gpio_init(kPinRtcInt);
    rtc_gpio_set_direction(kPinRtcInt, RTC_GPIO_MODE_INPUT_ONLY);
    rtc_gpio_pullup_en(kPinRtcInt);
    rtc_gpio_pulldown_dis(kPinRtcInt);

    rtc_gpio_init(kPinButtonOk);
    rtc_gpio_set_direction(kPinButtonOk, RTC_GPIO_MODE_INPUT_ONLY);
    rtc_gpio_pullup_en(kPinButtonOk);
    rtc_gpio_pulldown_dis(kPinButtonOk);

    rtc_gpio_init(kPinButtonDown);
    rtc_gpio_set_direction(kPinButtonDown, RTC_GPIO_MODE_INPUT_ONLY);
    rtc_gpio_pullup_en(kPinButtonDown);
    rtc_gpio_pulldown_dis(kPinButtonDown);
    vTaskDelay(pdMS_TO_TICKS(2));

    const int btn_ok_lvl = rtc_gpio_get_level(kPinButtonOk);
    if (btn_ok_lvl == 1) {
        esp_sleep_enable_ext1_wakeup_io(1ULL << kPinButtonOk, ESP_EXT1_WAKEUP_ANY_LOW);
    }

    ESP_LOGI(kTag, "entering indefinite AWAY deep sleep (btn_ok=%d)", btn_ok_lvl);
    vTaskDelay(pdMS_TO_TICKS(20));
    esp_deep_sleep_start();
}

void ZectrixPower::Shutdown() {
    SetPowerLed(false);
    gpio_hold_dis(kPinAudioI2cRail);
    gpio_set_level(kPinAudioI2cRail, 0);
    gpio_hold_en(kPinAudioI2cRail);

    gpio_hold_dis(kPinVbatLatch);
    gpio_set_level(kPinVbatLatch, 0);
    gpio_hold_en(kPinVbatLatch);
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_deep_sleep_start();
}

}  // namespace zectrix::power
