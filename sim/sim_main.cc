#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>

#include "zectrix_protocol.h"
#include "zectrix_ui.h"

namespace {

bool WritePbm(const std::string& path, const uint8_t frame[zectrix::ui::kFrameBytes]) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        return false;
    }
    std::fprintf(f, "P4\n%d %d\n", zectrix::ui::kPanelWidth, zectrix::ui::kPanelHeight);
    // In PBM P4: 1=black, 0=white. In Zectrix 1bpp: 1=white, 0=black -> invert bytes.
    uint8_t inverted[zectrix::ui::kFrameBytes];
    for (size_t i = 0; i < zectrix::ui::kFrameBytes; ++i) {
        inverted[i] = static_cast<uint8_t>(~frame[i]);
    }
    std::fwrite(inverted, 1, sizeof(inverted), f);
    std::fclose(f);
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string out_dir = argc > 1 ? argv[1] : "sim/output";
    std::filesystem::create_directories(out_dir);

    uint8_t frame[zectrix::ui::kFrameBytes];

    // 1. Sunny day (live HA values from 2026-12-16)
    zectrix::ui::DisplayState sunny = {};
    sunny.year = 2026;
    sunny.month = 12;
    sunny.day = 16;
    sunny.weekday = 3;  // WED
    sunny.hour = 15;
    sunny.minute = 10;
    sunny.time_valid = true;
    sunny.indoor_temp_x10 = 227;
    sunny.indoor_hum_x10 = 316;
    sunny.outdoor_temp_x10 = 34;
    sunny.outdoor_hum_x10 = 980;
    sunny.feels_like_x10 = 8;
    sunny.wind_speed_kmh = 7;
    sunny.wind_gust_kmh = 8;
    sunny.wind_dir_deg = 136;
    sunny.weather_code = zectrix::proto::WeatherCode::kSunny;
    sunny.next_sun_packed = zectrix::proto::PackNextSun(false, 15, 56);
    sunny.battery_pct = 84;
    sunny.battery_valid = true;
    sunny.sync_ok = true;
    sunny.has_synced = true;
    sunny.last_sync_hour = 15;
    sunny.last_sync_minute = 0;

    // 1. Sunny day (example values)
    zectrix::ui::RenderFull(sunny, frame);
    WritePbm(out_dir + "/01_sunny_day.pbm", frame);

    // 2. Rain + charging
    zectrix::ui::DisplayState rain = sunny;
    rain.hour = 19;
    rain.minute = 45;
    rain.indoor_temp_x10 = 218;
    rain.indoor_hum_x10 = 442;
    rain.outdoor_temp_x10 = 62;
    rain.outdoor_hum_x10 = 950;
    rain.feels_like_x10 = 41;
    rain.wind_speed_kmh = 18;
    rain.wind_gust_kmh = 34;
    rain.wind_dir_deg = 315;
    rain.weather_code = zectrix::proto::WeatherCode::kRainy;
    rain.battery_pct = 62;
    rain.charging = true;
    rain.usb_power = true;
    rain.last_sync_hour = 19;
    rain.last_sync_minute = 30;

    zectrix::ui::RenderFull(rain, frame);
    WritePbm(out_dir + "/02_rain_charging.pbm", frame);

    // 3. Winter night + negative outdoor temp + low battery + night badge
    zectrix::ui::DisplayState winter = sunny;
    winter.hour = 2;
    winter.minute = 15;
    winter.indoor_temp_x10 = 205;
    winter.indoor_hum_x10 = 350;
    winter.outdoor_temp_x10 = -124;
    winter.outdoor_hum_x10 = 780;
    winter.feels_like_x10 = -170;
    winter.wind_speed_kmh = 22;
    winter.wind_gust_kmh = 38;
    winter.wind_dir_deg = 315;
    winter.weather_code = zectrix::proto::WeatherCode::kSnowy;
    winter.next_sun_packed = zectrix::proto::PackNextSun(true, 7, 30);
    winter.battery_pct = 14;
    winter.night_mode = true;
    winter.last_sync_hour = 2;
    winter.last_sync_minute = 0;

    zectrix::ui::RenderFull(winter, frame);
    WritePbm(out_dir + "/03_winter_night_lowbat.pbm", frame);

    // 4. OTA screen
    zectrix::ui::OtaScreenState ota = {};
    std::snprintf(ota.hostname, sizeof(ota.hostname), "zectrix-weather.local");
    std::snprintf(ota.ip_addr, sizeof(ota.ip_addr), "192.168.1.42");
    std::snprintf(ota.fw_version, sizeof(ota.fw_version), "v1.4");
    std::snprintf(ota.status_line, sizeof(ota.status_line), "Ready for firmware upload");
    ota.battery_pct = 84;
    ota.battery_valid = true;
    ota.progress_pct = 45;

    zectrix::ui::RenderOtaScreen(ota, frame);
    WritePbm(out_dir + "/04_ota_mode.pbm", frame);

    // 5. Weather icon contact sheet (all 12 WeatherCode icons)
    zectrix::ui::RenderWeatherIconSheet(frame);
    WritePbm(out_dir + "/06_weather_icons_sheet.pbm", frame);

    // 6. Forecast screen (5 hourly + 3 daily)
    zectrix::ui::DisplayState forecast = sunny;
    forecast.weekday = 5;  // FRI
    forecast.day = 18;
    forecast.forecast_valid = true;
    forecast.hourly[0] = {16, static_cast<uint8_t>(zectrix::proto::WeatherCode::kCloudy), 8, 0};
    forecast.hourly[1] = {18, static_cast<uint8_t>(zectrix::proto::WeatherCode::kPartlyCloudyNight), 7, 15};
    forecast.hourly[2] = {20, static_cast<uint8_t>(zectrix::proto::WeatherCode::kRainy), 5, 45};
    forecast.hourly[3] = {22, static_cast<uint8_t>(zectrix::proto::WeatherCode::kPouring), 4, 80};
    forecast.hourly[4] = {0, static_cast<uint8_t>(zectrix::proto::WeatherCode::kClearNight), 2, 10};
    forecast.daily[0] = {6, static_cast<uint8_t>(zectrix::proto::WeatherCode::kRainy), 11, 6, 37};
    forecast.daily[1] = {0, static_cast<uint8_t>(zectrix::proto::WeatherCode::kPartlyCloudy), 16, 6, 62};
    forecast.daily[2] = {1, static_cast<uint8_t>(zectrix::proto::WeatherCode::kSnowy), -2, -7, 100};
    zectrix::ui::RenderForecast(forecast, frame);
    WritePbm(out_dir + "/07_forecast_screen.pbm", frame);

    // 7. Away Mode screen
    zectrix::ui::DisplayState away = sunny;
    away.day = 25;
    away.month = 12;
    away.hour = 9;
    away.minute = 40;
    away.battery_pct = 84;
    zectrix::ui::RenderAwayScreen(away, frame);
    WritePbm(out_dir + "/08_away_mode.pbm", frame);

    std::printf("Rendered 7 PBM frames into %s\n", out_dir.c_str());
    return 0;
}
