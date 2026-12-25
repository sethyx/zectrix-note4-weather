#pragma once

#include <cstdint>
#include <ctime>
#include <memory>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_err.h"
#include "rtc_pcf8563.h"

namespace zectrix::power {

inline constexpr gpio_num_t kPinButtonOk = GPIO_NUM_0;
inline constexpr gpio_num_t kPinChargeFull = GPIO_NUM_1;
inline constexpr gpio_num_t kPinChargeDetect = GPIO_NUM_2;
inline constexpr gpio_num_t kPinPowerLed = GPIO_NUM_3;
inline constexpr gpio_num_t kPinRtcInt = GPIO_NUM_5;
inline constexpr gpio_num_t kPinVbatLatch = GPIO_NUM_17;
inline constexpr gpio_num_t kPinButtonDown = GPIO_NUM_18;
inline constexpr gpio_num_t kPinNfcPower = GPIO_NUM_21;
inline constexpr gpio_num_t kPinButtonUp = GPIO_NUM_39;
inline constexpr gpio_num_t kPinAudioI2cRail = GPIO_NUM_42;
inline constexpr gpio_num_t kPinI2cSda = GPIO_NUM_47;
inline constexpr gpio_num_t kPinI2cScl = GPIO_NUM_48;
inline constexpr uint8_t kRtcI2cAddr = 0x51;

enum class WakeButton : uint8_t {
    kNone = 0,
    kOk,
    kDown,
};

enum class DownButtonAction : uint8_t {
    kNone = 0,
    kShortPress,
    kLongHold,  // >= 2 s: enter Away Mode
};

enum class OkButtonAction : uint8_t {
    kNone = 0,
    kShortPress,  // < 1 s: toggle Main <-> Forecast screen
    kMediumHold,  // 1 s .. 3 s: force ESP-NOW sync
    kLongHold,    // >= 3 s: enter Wi-Fi OTA mode
};

struct PowerSnapshot {
    bool battery_valid = false;
    uint16_t battery_mv = 0;
    uint8_t battery_pct = 0;
    bool usb_present = false;
    bool charging = false;
    bool charge_full = false;
};

class I2cPowerGuard {
public:
    I2cPowerGuard();
    ~I2cPowerGuard();

    I2cPowerGuard(const I2cPowerGuard&) = delete;
    I2cPowerGuard& operator=(const I2cPowerGuard&) = delete;
};

class ZectrixPower {
public:
    ZectrixPower();
    ~ZectrixPower();

    esp_err_t Init();

    PowerSnapshot ReadPowerSnapshot();
    void SetPowerLed(bool on);
    bool IsOkButtonPressed() const;
    bool IsUpButtonPressed() const;
    bool IsDownButtonPressed() const;
    WakeButton GetExt1WakeButton() const;
    bool WaitOkButtonHeldMs(uint32_t hold_ms) const;
    OkButtonAction ClassifyOkButtonWake(uint32_t boot_elapsed_ms);
    DownButtonAction ClassifyDownButtonWake(uint32_t boot_elapsed_ms);

    bool ReadRtcTime(tm& out_local_tm);
    bool WriteRtcTime(const tm& local_tm);
    void ClearRtcInterrupts();

    [[noreturn]] void EnterDeepSleep(uint32_t sleep_seconds,
                                     bool use_rtc_alarm,
                                     const tm* alarm_tm);

    [[noreturn]] void EnterAwaySleep();

    [[noreturn]] void Shutdown();

    bool has_rtc() const { return rtc_ != nullptr; }

private:
    esp_err_t InitGpio();
    esp_err_t InitI2cAndRtc();
    void InitBatteryAdc();
    bool ReadBattery(uint16_t* out_mv, uint8_t* out_pct);

    i2c_master_bus_handle_t i2c_bus_ = nullptr;
    adc_oneshot_unit_handle_t adc_handle_ = nullptr;
    adc_cali_handle_t adc_cali_ = nullptr;
    std::unique_ptr<RtcPcf8563> rtc_;
};

}  // namespace zectrix::power
