#pragma once

#include <cstddef>
#include <cstdint>

#include "zectrix_protocol.h"

namespace zectrix::ui {

inline constexpr int kPanelWidth = 400;
inline constexpr int kPanelHeight = 300;
inline constexpr int kFrameStride = kPanelWidth / 8;
inline constexpr size_t kFrameBytes = kFrameStride * kPanelHeight;  // 15000

struct UiRect {
    int x;
    int y;
    int width;
    int height;
};

// x=16 and width=232 are both multiples of 8 for clean SSD2683 partial refresh.
inline constexpr UiRect kClockPartialRect = {16, 40, 232, 120};
inline constexpr size_t kMaxClockPartialBytes = ((240 + 7) / 8) * 120;  // 3600

struct DisplayState {
    uint16_t year = 2026;
    uint8_t month = 1;
    uint8_t day = 1;
    uint8_t weekday = 0;  // 0 = Sunday .. 6 = Saturday
    uint8_t hour = 0;
    uint8_t minute = 0;
    bool time_valid = false;

    int16_t indoor_temp_x10 = proto::kInvalidTempX10;
    uint16_t indoor_hum_x10 = proto::kInvalidUint16;
    int16_t outdoor_temp_x10 = proto::kInvalidTempX10;
    uint16_t outdoor_hum_x10 = proto::kInvalidUint16;
    int16_t feels_like_x10 = proto::kInvalidTempX10;
    uint8_t wind_speed_kmh = proto::kInvalidUint8;
    uint8_t wind_gust_kmh = proto::kInvalidUint8;
    uint16_t wind_dir_deg = proto::kInvalidUint16;

    proto::WeatherCode weather_code = proto::WeatherCode::kUnknown;
    uint16_t next_sun_packed = proto::kInvalidUint16;  // bit15: 1=rise/0=set, bits0..10: min

    uint8_t battery_pct = 0;
    uint16_t battery_mv = 0;
    bool battery_valid = false;
    bool charging = false;
    bool charge_full = false;
    bool usb_power = false;

    bool night_mode = false;
    bool sync_ok = false;
    bool has_synced = false;
    uint8_t last_sync_hour = 0;
    uint8_t last_sync_minute = 0;

    bool forecast_valid = false;
    proto::HourlySlot hourly[proto::kHourlyForecastCount] = {
        {proto::kInvalidUint8, 0, proto::kInvalidInt8, proto::kInvalidUint8},
        {proto::kInvalidUint8, 0, proto::kInvalidInt8, proto::kInvalidUint8},
        {proto::kInvalidUint8, 0, proto::kInvalidInt8, proto::kInvalidUint8},
        {proto::kInvalidUint8, 0, proto::kInvalidInt8, proto::kInvalidUint8},
        {proto::kInvalidUint8, 0, proto::kInvalidInt8, proto::kInvalidUint8},
    };
    proto::DailySlot daily[proto::kDailyForecastCount] = {
        {proto::kInvalidUint8, 0, proto::kInvalidInt8, proto::kInvalidInt8, proto::kInvalidUint8},
        {proto::kInvalidUint8, 0, proto::kInvalidInt8, proto::kInvalidInt8, proto::kInvalidUint8},
        {proto::kInvalidUint8, 0, proto::kInvalidInt8, proto::kInvalidInt8, proto::kInvalidUint8},
    };
};

struct OtaScreenState {
    char hostname[48] = "zectrix-weather.local";
    char ip_addr[24] = "0.0.0.0";
    char fw_version[16] = "v1.0";
    char status_line[64] = "Connecting to Wi-Fi...";
    uint8_t battery_pct = 0;
    bool battery_valid = false;
    bool charging = false;
    bool charge_full = false;
    int progress_pct = -1;  // <0 = indeterminate/idle
};

void RenderFull(const DisplayState& state, uint8_t out_frame[kFrameBytes]);

void RenderForecast(const DisplayState& state, uint8_t out_frame[kFrameBytes]);

void RenderOtaScreen(const OtaScreenState& state, uint8_t out_frame[kFrameBytes]);

void RenderAwayScreen(const DisplayState& state, uint8_t out_frame[kFrameBytes]);

void RenderWeatherIconSheet(uint8_t out_frame[kFrameBytes]);

bool ExtractRect1bpp(const uint8_t frame[kFrameBytes],
                     UiRect rect,
                     uint8_t* out_patch,
                     size_t out_size);

}  // namespace zectrix::ui
