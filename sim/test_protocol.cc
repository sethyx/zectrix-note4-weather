#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

#include "sleep_scheduler.h"
#include "zectrix_protocol.h"
#include "zectrix_ui.h"

namespace {

void TestCrcKnownVector() {
    const char* msg = "123456789";
    const uint16_t crc = zectrix::proto::Crc16Ccitt(
        reinterpret_cast<const uint8_t*>(msg), 9);
    assert(crc == 0x29B1U);
}

void TestRequestRoundTrip() {
    zectrix::proto::SyncRequest req = {};
    req.seq = 42;
    req.battery_mv = 4085;
    req.battery_pct = 84;
    req.charge_flags = zectrix::proto::kChargeBatteryValid | zectrix::proto::kChargeUsbPresent;
    req.wake_reason = zectrix::proto::kWakePeriodic;
    req.error_flags = 0;
    req.fw_version_major_minor = zectrix::proto::PackFwVersion(1, 3);
    zectrix::proto::FinalizeRequest(req);

    uint8_t raw[sizeof(req)];
    std::memcpy(raw, &req, sizeof(req));

    zectrix::proto::SyncRequest parsed = {};
    assert(zectrix::proto::ValidateRequest(raw, sizeof(raw), parsed));
    assert(parsed.seq == 42);
    assert(parsed.battery_mv == 4085);
    assert(parsed.battery_pct == 84);
    assert(zectrix::proto::FwMajor(parsed.fw_version_major_minor) == 1);
    assert(zectrix::proto::FwMinor(parsed.fw_version_major_minor) == 3);

    // Corrupt a byte -> must fail CRC
    raw[5] ^= 0x01;
    assert(!zectrix::proto::ValidateRequest(raw, sizeof(raw), parsed));
}

void TestResponseRoundTrip() {
    zectrix::proto::SyncResponse resp = {};
    resp.seq = 7;
    resp.cmd_flags = zectrix::proto::kCmdEnterOta;
    resp.weather_code = static_cast<uint8_t>(zectrix::proto::WeatherCode::kRainy);
    resp.sync_interval_min = 30;
    resp.night_clock_interval_min = 15;
    resp.unix_epoch = 1797430200U;
    resp.tz_offset_min = 60;
    resp.indoor_temp_x10 = 227;
    resp.indoor_hum_x10 = 316;
    resp.outdoor_temp_x10 = -124;
    resp.outdoor_hum_x10 = 780;
    resp.feels_like_x10 = -170;
    resp.wind_speed_kmh = 14;
    resp.wind_gust_kmh = 28;
    resp.wind_dir_deg = 136;
    resp.hourly[0] = {16, static_cast<uint8_t>(zectrix::proto::WeatherCode::kCloudy), 8, 10};
    resp.hourly[1] = {18, static_cast<uint8_t>(zectrix::proto::WeatherCode::kPartlyCloudyNight), 6, 20};
    resp.hourly[2] = {20, static_cast<uint8_t>(zectrix::proto::WeatherCode::kRainy), 4, 55};
    resp.hourly[3] = {22, static_cast<uint8_t>(zectrix::proto::WeatherCode::kPouring), 3, 85};
    resp.hourly[4] = {0, static_cast<uint8_t>(zectrix::proto::WeatherCode::kClearNight), 1, 5};
    resp.daily[0] = {6, static_cast<uint8_t>(zectrix::proto::WeatherCode::kRainy), 11, 6, 37};
    resp.daily[1] = {0, static_cast<uint8_t>(zectrix::proto::WeatherCode::kPartlyCloudy), 16, 6, 62};
    resp.daily[2] = {1, static_cast<uint8_t>(zectrix::proto::WeatherCode::kSnowy), -2, -7, 90};
    resp.next_sun_packed = zectrix::proto::PackNextSun(true, 7, 30);
    zectrix::proto::FinalizeResponse(resp);

    uint8_t raw[sizeof(resp)];
    std::memcpy(raw, &resp, sizeof(resp));

    zectrix::proto::SyncResponse parsed = {};
    assert(sizeof(parsed) == 67);
    assert(zectrix::proto::ValidateResponse(raw, sizeof(raw), parsed));
    assert(parsed.version == 4);
    assert(parsed.seq == 7);
    assert(parsed.outdoor_temp_x10 == -124);
    assert(parsed.wind_speed_kmh == 14);
    assert(parsed.wind_gust_kmh == 28);
    assert(parsed.wind_dir_deg == 136);
    assert((parsed.cmd_flags & zectrix::proto::kCmdEnterOta) != 0);
    assert(parsed.hourly[2].hour == 20);
    assert(parsed.hourly[2].precip_prob_pct == 55);
    assert(parsed.daily[2].weekday == 1);
    assert(parsed.daily[2].temp_low_c == -7);
    assert(zectrix::proto::SunIsSunrise(parsed.next_sun_packed));
    assert(zectrix::proto::SunHour(parsed.next_sun_packed) == 7);
    assert(zectrix::proto::SunMinute(parsed.next_sun_packed) == 30);

    // Corrupt a forecast byte -> must fail CRC
    raw[52] ^= 0x80;
    assert(!zectrix::proto::ValidateResponse(raw, sizeof(raw), parsed));
}

void TestScheduler() {
    zectrix::sched::ScheduleConfig cfg = {};
    cfg.night_start_hour = 0;
    cfg.night_end_hour = 6;
    cfg.night_clock_interval_min = 15;
    cfg.day_sync_interval_min = 30;
    cfg.night_sync_interval_min = 60;
    cfg.full_refresh_every_partials = 60;

    assert(zectrix::sched::IsNightHour(0, 0, 6));
    assert(zectrix::sched::IsNightHour(5, 0, 6));
    assert(!zectrix::sched::IsNightHour(6, 0, 6));
    assert(!zectrix::sched::IsNightHour(15, 0, 6));
    // Wrap-around window 23..6
    assert(zectrix::sched::IsNightHour(23, 23, 6));
    assert(zectrix::sched::IsNightHour(2, 23, 6));
    assert(!zectrix::sched::IsNightHour(22, 23, 6));

    // Daytime 15:10:03 -> 57s
    tm t = {};
    t.tm_year = 126;
    t.tm_mon = 11;
    t.tm_mday = 16;
    t.tm_hour = 15;
    t.tm_min = 10;
    t.tm_sec = 3;
    tm alarm = {};
    uint32_t s = zectrix::sched::ComputeNextWakeSeconds(t, cfg, &alarm);
    assert(s == 57);
    assert(alarm.tm_hour == 15 && alarm.tm_min == 11 && alarm.tm_sec == 0);

    // Midnight boundary 23:59:10 -> 50s (lands at 00:00:00)
    t.tm_hour = 23;
    t.tm_min = 59;
    t.tm_sec = 10;
    s = zectrix::sched::ComputeNextWakeSeconds(t, cfg, &alarm);
    assert(s == 50);
    assert(alarm.tm_hour == 0 && alarm.tm_min == 0);

    // Night mode 00:00:02 -> 898s (00:15:00)
    t.tm_hour = 0;
    t.tm_min = 0;
    t.tm_sec = 2;
    s = zectrix::sched::ComputeNextWakeSeconds(t, cfg, &alarm);
    assert(s == 898);
    assert(alarm.tm_hour == 0 && alarm.tm_min == 15);

    // Night end clamp 05:50:00 -> 600s (06:00:00)
    t.tm_hour = 5;
    t.tm_min = 50;
    t.tm_sec = 0;
    s = zectrix::sched::ComputeNextWakeSeconds(t, cfg, &alarm);
    assert(s == 600);
    assert(alarm.tm_hour == 6 && alarm.tm_min == 0);

    assert(!zectrix::sched::IsSyncDue(1000 + 29 * 60, 1000, false, cfg));
    assert(zectrix::sched::IsSyncDue(1000 + 30 * 60 - 5, 1000, false, cfg));
    assert(!zectrix::sched::IsSyncDue(1000 + 45 * 60, 1000, true, cfg));
    assert(zectrix::sched::IsSyncDue(1000 + 60 * 60, 1000, true, cfg));

    // 23:00..06:00 night mode, hourly clock, no night weather syncs
    zectrix::sched::ScheduleConfig night_cfg = cfg;
    night_cfg.night_start_hour = 23;
    night_cfg.night_end_hour = 6;
    night_cfg.night_clock_interval_min = 60;
    night_cfg.night_sync_interval_min = 0;

    t.tm_hour = 23;
    t.tm_min = 0;
    t.tm_sec = 2;
    s = zectrix::sched::ComputeNextWakeSeconds(t, night_cfg, &alarm);
    assert(s == 3598);
    assert(alarm.tm_hour == 0 && alarm.tm_min == 0 && alarm.tm_sec == 0);

    t.tm_hour = 5;
    t.tm_min = 0;
    t.tm_sec = 5;
    s = zectrix::sched::ComputeNextWakeSeconds(t, night_cfg, &alarm);
    assert(s == 3595);
    assert(alarm.tm_hour == 6 && alarm.tm_min == 0 && alarm.tm_sec == 0);

    assert(!zectrix::sched::IsSyncDue(1000 + 4 * 3600, 1000, true, night_cfg));
    assert(zectrix::sched::IsSyncDue(1000 + 4 * 3600, 1000, false, night_cfg));
    assert(zectrix::sched::IsSyncDue(1000, 0, true, night_cfg));
}

void TestPartialRectAlignment() {
    const auto r = zectrix::ui::kClockPartialRect;
    assert((r.x % 8) == 0);
    assert((r.width % 8) == 0);
    assert(r.x + r.width <= zectrix::ui::kPanelWidth);
    assert(r.y + r.height <= zectrix::ui::kPanelHeight);

    uint8_t frame[zectrix::ui::kFrameBytes];
    zectrix::ui::DisplayState st = {};
    st.time_valid = true;
    st.hour = 12;
    st.minute = 34;
    zectrix::ui::RenderFull(st, frame);

    const size_t patch_bytes = static_cast<size_t>((r.width + 7) / 8) * r.height;
    assert(patch_bytes <= zectrix::ui::kMaxClockPartialBytes);
    std::vector<uint8_t> patch(patch_bytes);
    assert(zectrix::ui::ExtractRect1bpp(frame, r, patch.data(), patch.size()));
    assert(!zectrix::ui::ExtractRect1bpp(frame, r, patch.data(), patch.size() - 1));
}

void TestAwayModeProtocolAndRender() {
    assert(zectrix::proto::kCmdEnterAway == 0x02);
    assert(zectrix::proto::kWakeButtonAway == 4);

    zectrix::proto::SyncRequest req = {};
    req.seq = 9;
    req.wake_reason = zectrix::proto::kWakeButtonAway;
    zectrix::proto::FinalizeRequest(req);

    uint8_t req_raw[sizeof(req)];
    std::memcpy(req_raw, &req, sizeof(req));
    zectrix::proto::SyncRequest req_parsed = {};
    assert(zectrix::proto::ValidateRequest(req_raw, sizeof(req_raw), req_parsed));
    assert(req_parsed.wake_reason == zectrix::proto::kWakeButtonAway);

    zectrix::proto::SyncResponse resp = {};
    resp.seq = 9;
    resp.cmd_flags = zectrix::proto::kCmdEnterAway;
    zectrix::proto::FinalizeResponse(resp);

    uint8_t resp_raw[sizeof(resp)];
    std::memcpy(resp_raw, &resp, sizeof(resp));
    zectrix::proto::SyncResponse resp_parsed = {};
    assert(zectrix::proto::ValidateResponse(resp_raw, sizeof(resp_raw), resp_parsed));
    assert((resp_parsed.cmd_flags & zectrix::proto::kCmdEnterAway) != 0);

    zectrix::ui::DisplayState away = {};
    away.time_valid = true;
    away.month = 12;
    away.day = 25;
    away.hour = 9;
    away.minute = 40;
    away.battery_valid = true;
    away.battery_pct = 84;
    uint8_t frame[zectrix::ui::kFrameBytes];
    zectrix::ui::RenderAwayScreen(away, frame);
    bool has_black = false;
    bool has_white = false;
    for (size_t i = 0; i < sizeof(frame); ++i) {
        if (frame[i] != 0xFF) has_black = true;
        if (frame[i] != 0x00) has_white = true;
    }
    assert(has_black && has_white);
}

void TestFeelsLikeVisibility() {
    uint8_t frame_equal[zectrix::ui::kFrameBytes];
    uint8_t frame_invalid[zectrix::ui::kFrameBytes];
    uint8_t frame_diff[zectrix::ui::kFrameBytes];

    zectrix::ui::DisplayState st = {};
    st.time_valid = true;
    st.hour = 15;
    st.minute = 10;
    st.outdoor_temp_x10 = 34;
    st.outdoor_hum_x10 = 800;

    st.feels_like_x10 = 34;
    zectrix::ui::RenderFull(st, frame_equal);

    st.feels_like_x10 = zectrix::proto::kInvalidTempX10;
    zectrix::ui::RenderFull(st, frame_invalid);

    st.feels_like_x10 = 33;
    zectrix::ui::RenderFull(st, frame_diff);

    assert(std::memcmp(frame_equal, frame_invalid, sizeof(frame_equal)) == 0);
    assert(std::memcmp(frame_equal, frame_diff, sizeof(frame_equal)) != 0);
}

}  // namespace

int main() {
    TestCrcKnownVector();
    TestRequestRoundTrip();
    TestResponseRoundTrip();
    TestScheduler();
    TestPartialRectAlignment();
    TestAwayModeProtocolAndRender();
    TestFeelsLikeVisibility();
    std::printf("All protocol, scheduler, and UI rect tests PASSED.\n");
    return 0;
}
