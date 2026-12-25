#pragma once

#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace zectrix::proto {

constexpr uint16_t kProtocolMagic = 0x5A34;  // 'Z', '4'
constexpr uint8_t kProtocolVersion = 4;

constexpr size_t kHourlyForecastCount = 5;
constexpr size_t kDailyForecastCount = 3;

constexpr int16_t kInvalidTempX10 = INT16_MIN;
constexpr uint16_t kInvalidUint16 = 0xFFFF;
constexpr uint8_t kInvalidUint8 = 0xFF;
constexpr int8_t kInvalidInt8 = INT8_MIN;

enum class WeatherCode : uint8_t {
    kUnknown = 0,
    kSunny = 1,
    kClearNight = 2,
    kPartlyCloudy = 3,
    kPartlyCloudyNight = 4,
    kCloudy = 5,
    kFog = 6,
    kRainy = 7,
    kPouring = 8,
    kSnowy = 9,
    kLightning = 10,
    kWindy = 11,
};

enum CmdFlags : uint8_t {
    kCmdNone = 0,
    kCmdEnterOta = 1 << 0,
    kCmdEnterAway = 1 << 1,
    kCmdNightModeEnabled = 1 << 2,
};

enum ChargeFlags : uint8_t {
    kChargeNone = 0,
    kChargeUsbPresent = 1 << 0,
    kChargeCharging = 1 << 1,
    kChargeFull = 1 << 2,
    kChargeBatteryValid = 1 << 3,
};

enum WakeReasonCode : uint8_t {
    kWakeColdBoot = 0,
    kWakePeriodic = 1,
    kWakeButtonSync = 2,
    kWakeTimerFallback = 3,
    kWakeButtonAway = 4,
};

struct __attribute__((packed)) SyncRequest {
    uint16_t magic;
    uint8_t version;
    uint8_t seq;
    uint16_t battery_mv;
    uint8_t battery_pct;
    uint8_t charge_flags;
    uint8_t wake_reason;
    uint8_t error_flags;
    uint16_t fw_version_major_minor;  // (major << 8) | minor
    uint16_t crc16;
};

struct __attribute__((packed)) HourlySlot {
    uint8_t hour;             // 0..23 local, 0xFF = invalid
    uint8_t weather_code;     // WeatherCode
    int8_t temp_c;            // rounded °C, INT8_MIN = invalid
    uint8_t precip_prob_pct;  // 0..100, 0xFF = invalid
};

struct __attribute__((packed)) DailySlot {
    uint8_t weekday;          // 0=SUN..6=SAT, 0xFF = invalid
    uint8_t weather_code;     // WeatherCode
    int8_t temp_high_c;       // rounded °C, INT8_MIN = invalid
    int8_t temp_low_c;        // rounded °C, INT8_MIN = invalid
    uint8_t precip_prob_pct;  // 0..100, 0xFF = invalid
};

struct __attribute__((packed)) SyncResponse {
    uint16_t magic;
    uint8_t version;
    uint8_t seq;
    uint8_t cmd_flags;
    uint8_t weather_code;
    uint8_t sync_interval_min;
    uint8_t night_clock_interval_min;
    uint32_t unix_epoch;
    int16_t tz_offset_min;
    int16_t indoor_temp_x10;
    uint16_t indoor_hum_x10;
    int16_t outdoor_temp_x10;
    uint16_t outdoor_hum_x10;
    int16_t feels_like_x10;
    uint8_t wind_speed_kmh;  // rounded km/h, 0xFF = invalid
    uint8_t wind_gust_kmh;   // rounded km/h, 0xFF = invalid
    uint16_t wind_dir_deg;   // 0..359 deg (10m avg), 0xFFFF = invalid
    HourlySlot hourly[kHourlyForecastCount];
    DailySlot daily[kDailyForecastCount];
    uint16_t next_sun_packed;  // bit15: 1=sunrise/0=sunset, bits0..10: min since midnight, 0xFFFF=invalid
    uint16_t crc16;
};

static_assert(sizeof(SyncRequest) == 14, "SyncRequest size mismatch");
static_assert(sizeof(HourlySlot) == 4, "HourlySlot size mismatch");
static_assert(sizeof(DailySlot) == 5, "DailySlot size mismatch");
static_assert(sizeof(SyncResponse) == 67, "SyncResponse size mismatch");

inline uint16_t PackNextSun(bool is_sunrise, uint8_t hour, uint8_t minute) {
    if (hour > 23 || minute > 59) {
        return kInvalidUint16;
    }
    const uint16_t mins = static_cast<uint16_t>(hour * 60U + minute);
    return static_cast<uint16_t>((is_sunrise ? 0x8000U : 0x0000U) | mins);
}

inline bool SunIsSunrise(uint16_t packed) {
    return (packed & 0x8000U) != 0;
}

inline uint8_t SunHour(uint16_t packed) {
    return static_cast<uint8_t>((packed & 0x07FFU) / 60U);
}

inline uint8_t SunMinute(uint16_t packed) {
    return static_cast<uint8_t>((packed & 0x07FFU) % 60U);
}

inline uint16_t PackFwVersion(uint8_t major, uint8_t minor) {
    return static_cast<uint16_t>((static_cast<uint16_t>(major) << 8) | minor);
}

inline uint8_t FwMajor(uint16_t packed) {
    return static_cast<uint8_t>((packed >> 8) & 0xFF);
}

inline uint8_t FwMinor(uint16_t packed) {
    return static_cast<uint8_t>(packed & 0xFF);
}

inline uint16_t Crc16Ccitt(const uint8_t* data, size_t len) {
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; ++i) {
        crc ^= static_cast<uint16_t>(data[i]) << 8;
        for (int bit = 0; bit < 8; ++bit) {
            if ((crc & 0x8000U) != 0) {
                crc = static_cast<uint16_t>((crc << 1) ^ 0x1021U);
            } else {
                crc = static_cast<uint16_t>(crc << 1);
            }
        }
    }
    return crc;
}

inline void FinalizeRequest(SyncRequest& req) {
    req.magic = kProtocolMagic;
    req.version = kProtocolVersion;
    req.crc16 = Crc16Ccitt(reinterpret_cast<const uint8_t*>(&req),
                           sizeof(SyncRequest) - sizeof(req.crc16));
}

inline bool ValidateRequest(const uint8_t* bytes, size_t len, SyncRequest& out) {
    if (bytes == nullptr || len != sizeof(SyncRequest)) {
        return false;
    }
    std::memcpy(&out, bytes, sizeof(SyncRequest));
    if (out.magic != kProtocolMagic || out.version != kProtocolVersion) {
        return false;
    }
    const uint16_t expected = Crc16Ccitt(
        reinterpret_cast<const uint8_t*>(&out),
        sizeof(SyncRequest) - sizeof(out.crc16));
    return out.crc16 == expected;
}

inline void FinalizeResponse(SyncResponse& resp) {
    resp.magic = kProtocolMagic;
    resp.version = kProtocolVersion;
    resp.crc16 = Crc16Ccitt(reinterpret_cast<const uint8_t*>(&resp),
                            sizeof(SyncResponse) - sizeof(resp.crc16));
}

inline bool ValidateResponse(const uint8_t* bytes, size_t len, SyncResponse& out) {
    if (bytes == nullptr || len != sizeof(SyncResponse)) {
        return false;
    }
    std::memcpy(&out, bytes, sizeof(SyncResponse));
    if (out.magic != kProtocolMagic || out.version != kProtocolVersion) {
        return false;
    }
    const uint16_t expected = Crc16Ccitt(
        reinterpret_cast<const uint8_t*>(&out),
        sizeof(SyncResponse) - sizeof(out.crc16));
    return out.crc16 == expected;
}

inline const char* WeatherLabel(WeatherCode code) {
    switch (code) {
        case WeatherCode::kSunny:
            return "SUNNY";
        case WeatherCode::kClearNight:
            return "CLEAR";
        case WeatherCode::kPartlyCloudy:
        case WeatherCode::kPartlyCloudyNight:
            return "P.CLOUDY";
        case WeatherCode::kCloudy:
            return "CLOUDY";
        case WeatherCode::kFog:
            return "FOG";
        case WeatherCode::kRainy:
            return "RAIN";
        case WeatherCode::kPouring:
            return "HEAVY RAIN";
        case WeatherCode::kSnowy:
            return "SNOW";
        case WeatherCode::kLightning:
            return "STORM";
        case WeatherCode::kWindy:
            return "WINDY";
        case WeatherCode::kUnknown:
        default:
            return "WEATHER";
    }
}

}  // namespace zectrix::proto
