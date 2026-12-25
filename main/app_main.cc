#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#include "espnow_sync.h"
#include "ota_server.h"
#include "rtc_state.h"
#include "sleep_scheduler.h"
#include "zectrix_epd.h"
#include "zectrix_power.h"
#include "zectrix_protocol.h"
#include "zectrix_ui.h"

namespace {

constexpr char kTag[] = "zectrix_app";
constexpr uint8_t kFwMajor = 1;
constexpr uint8_t kFwMinor = 4;

RTC_DATA_ATTR zectrix::app::PersistentRtcState g_rtc = {};

// Static 1bpp frame buffers in BSS/SPIRAM-safe static storage (33.6 KB total).
uint8_t g_prev_frame[zectrix::ui::kFrameBytes];
uint8_t g_next_frame[zectrix::ui::kFrameBytes];
uint8_t g_partial_patch[zectrix::ui::kMaxClockPartialBytes];

void InitNvs() {
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
}

uint32_t LocalTmToUtcEpoch(const tm& local_tm, int16_t tz_offset_min) {
    tm copy = local_tm;
    copy.tm_isdst = 0;
    const time_t local_sec = std::mktime(&copy);
    if (local_sec == static_cast<time_t>(-1)) {
        return 0;
    }
    const int64_t utc_sec = static_cast<int64_t>(local_sec) -
                            static_cast<int64_t>(tz_offset_min) * 60LL;
    return utc_sec > 0 ? static_cast<uint32_t>(utc_sec) : 0;
}

void UtcEpochToLocalTm(uint32_t utc_epoch, int16_t tz_offset_min, tm& out_local_tm) {
    const time_t local_sec = static_cast<time_t>(utc_epoch) +
                             static_cast<time_t>(tz_offset_min) * 60;
    gmtime_r(&local_sec, &out_local_tm);
}

bool NonClockStateChanged(const zectrix::ui::DisplayState& a,
                          const zectrix::ui::DisplayState& b) {
    return a.year != b.year || a.month != b.month || a.day != b.day ||
           a.weekday != b.weekday || a.time_valid != b.time_valid ||
           a.indoor_temp_x10 != b.indoor_temp_x10 ||
           a.indoor_hum_x10 != b.indoor_hum_x10 ||
           a.outdoor_temp_x10 != b.outdoor_temp_x10 ||
           a.outdoor_hum_x10 != b.outdoor_hum_x10 ||
           a.feels_like_x10 != b.feels_like_x10 ||
           a.wind_speed_kmh != b.wind_speed_kmh ||
           a.wind_gust_kmh != b.wind_gust_kmh ||
           a.wind_dir_deg != b.wind_dir_deg ||
           a.weather_code != b.weather_code ||
           a.next_sun_packed != b.next_sun_packed ||
           a.battery_pct != b.battery_pct ||
           a.battery_valid != b.battery_valid ||
           a.charging != b.charging ||
           a.charge_full != b.charge_full ||
           a.usb_power != b.usb_power ||
           a.night_mode != b.night_mode ||
           a.sync_ok != b.sync_ok ||
           a.has_synced != b.has_synced ||
           a.last_sync_hour != b.last_sync_hour ||
           a.last_sync_minute != b.last_sync_minute;
}

uint8_t BuildChargeFlags(const zectrix::power::PowerSnapshot& p) {
    uint8_t f = zectrix::proto::kChargeNone;
    if (p.usb_present) f |= zectrix::proto::kChargeUsbPresent;
    if (p.charging) f |= zectrix::proto::kChargeCharging;
    if (p.charge_full) f |= zectrix::proto::kChargeFull;
    if (p.battery_valid) f |= zectrix::proto::kChargeBatteryValid;
    return f;
}

}  // namespace

extern "C" void app_main(void) {
    // Keep C time math purely UTC-linear so local_tm <-> epoch with tz_offset_min is exact.
    setenv("TZ", "UTC0", 1);
    tzset();

    InitNvs();

    zectrix::power::ZectrixPower power;
    ESP_ERROR_CHECK(power.Init());

    zectrix_epd_config_t epd_cfg = {};
    zectrix_epd_get_default_config(&epd_cfg);
    zectrix_epd_handle_t epd = nullptr;
    ESP_ERROR_CHECK(zectrix_epd_new(&epd_cfg, &epd));

    char fw_str[16] = {};
    std::snprintf(fw_str, sizeof(fw_str), "v%u.%u", kFwMajor, kFwMinor);

    const esp_sleep_wakeup_cause_t wake_cause = esp_sleep_get_wakeup_cause();
    const bool cold_boot = (g_rtc.magic != zectrix::app::kRtcStateMagic) ||
                           (wake_cause == ESP_SLEEP_WAKEUP_UNDEFINED);
    ESP_LOGI(kTag, "boot wake_cause=%d cold_boot=%d",
             static_cast<int>(wake_cause), cold_boot ? 1 : 0);
    if (cold_boot) {
        std::memset(&g_rtc, 0, sizeof(g_rtc));
        g_rtc.magic = zectrix::app::kRtcStateMagic;
        g_rtc.sync_interval_min = CONFIG_ZECTRIX_SYNC_INTERVAL_MIN;
        g_rtc.night_clock_interval_min = CONFIG_ZECTRIX_NIGHT_CLOCK_INTERVAL_MIN;
        g_rtc.last_rendered = {};
    }

    // Check wake source: returning from Away Mode, DOWN long-press (Away), or OK actions.
    bool force_sync = cold_boot;
    bool skip_sync = false;
    bool enter_ota = false;
    bool enter_away = false;
    bool skip_render_and_sleep = false;
    bool page_toggled = false;

    if (!cold_boot && g_rtc.away_mode) {
        // Waking from Away Mode (single OK press) -> immediate sync and resume Main screen.
        g_rtc.away_mode = false;
        g_rtc.active_page = 0;
        g_rtc.has_rendered = false;
        force_sync = true;
        ESP_LOGI(kTag, "Resuming from Away Mode -> immediate sync");
    } else if (wake_cause == ESP_SLEEP_WAKEUP_EXT1) {
        const auto wake_btn = power.GetExt1WakeButton();
        if (wake_btn == zectrix::power::WakeButton::kDown || power.IsDownButtonPressed()) {
            const uint32_t boot_ms = static_cast<uint32_t>(esp_timer_get_time() / 1000LL);
            const auto down_act = power.ClassifyDownButtonWake(boot_ms);
            ESP_LOGI(kTag, "DOWN button action=%d", static_cast<int>(down_act));
            if (down_act == zectrix::power::DownButtonAction::kLongHold) {
                enter_away = true;
                force_sync = true;
                g_rtc.active_page = 0;
            } else {
                skip_sync = true;
                skip_render_and_sleep = true;
            }
        } else {
            const uint32_t boot_ms = static_cast<uint32_t>(esp_timer_get_time() / 1000LL);
            const auto action = power.ClassifyOkButtonWake(boot_ms);
            ESP_LOGI(kTag, "OK button action=%d", static_cast<int>(action));
            if (action == zectrix::power::OkButtonAction::kLongHold) {
                enter_ota = true;
                g_rtc.active_page = 0;
            } else if (action == zectrix::power::OkButtonAction::kMediumHold) {
                force_sync = true;
                g_rtc.active_page = 0;
            } else if (action == zectrix::power::OkButtonAction::kShortPress) {
                g_rtc.active_page = (g_rtc.active_page == 0) ? 1 : 0;
                page_toggled = true;
                skip_sync = true;
            }
        }
    } else if (cold_boot && power.IsOkButtonPressed()) {
        const uint32_t boot_ms = static_cast<uint32_t>(esp_timer_get_time() / 1000LL);
        const auto action = power.ClassifyOkButtonWake(boot_ms);
        if (action == zectrix::power::OkButtonAction::kLongHold) {
            enter_ota = true;
        }
    } else if (g_rtc.active_page != 0) {
        // 30-second auto-return timer expired -> go back to Main clock screen.
        g_rtc.active_page = 0;
        page_toggled = true;
    }

    if (skip_render_and_sleep) {
        tm local_tm = {};
        const bool rtc_valid = power.ReadRtcTime(local_tm);
        zectrix::sched::ScheduleConfig sched_cfg = {};
        sched_cfg.night_start_hour = CONFIG_ZECTRIX_NIGHT_START_HOUR;
        sched_cfg.night_end_hour = CONFIG_ZECTRIX_NIGHT_END_HOUR;
        sched_cfg.night_clock_interval_min = CONFIG_ZECTRIX_NIGHT_CLOCK_INTERVAL_MIN;
        sched_cfg.day_sync_interval_min =
            g_rtc.sync_interval_min > 0 ? g_rtc.sync_interval_min
                                        : CONFIG_ZECTRIX_SYNC_INTERVAL_MIN;
        sched_cfg.night_sync_interval_min = CONFIG_ZECTRIX_NIGHT_SYNC_INTERVAL_MIN;
        sched_cfg.full_refresh_every_partials = CONFIG_ZECTRIX_FULL_REFRESH_EVERY_PARTIALS;

        uint32_t sleep_sec = 60;
        bool use_rtc_alarm = false;
        tm alarm_tm = {};
        if (g_rtc.active_page != 0) {
            sleep_sec = 30;
        } else if (rtc_valid) {
            sleep_sec = zectrix::sched::ComputeNextWakeSeconds(local_tm, sched_cfg, &alarm_tm);
            use_rtc_alarm = sleep_sec > 255;
        }
        zectrix_epd_del(epd);
        power.EnterDeepSleep(sleep_sec, use_rtc_alarm, use_rtc_alarm ? &alarm_tm : nullptr);
    }

    if (enter_ota) {
        zectrix::ota::RunOtaMode(power, epd, fw_str);
        // After OTA cancels/times out, force a fresh sync and full redraw.
        force_sync = true;
        skip_sync = false;
        g_rtc.has_rendered = false;
        g_rtc.active_page = 0;
    }

    // Read current time from PCF8563 RTC.
    tm local_tm = {};
    bool rtc_valid = power.ReadRtcTime(local_tm);
    uint32_t current_utc_epoch =
        rtc_valid ? LocalTmToUtcEpoch(local_tm, g_rtc.tz_offset_min) : 0;

    zectrix::sched::ScheduleConfig sched_cfg = {};
    sched_cfg.night_start_hour = CONFIG_ZECTRIX_NIGHT_START_HOUR;
    sched_cfg.night_end_hour = CONFIG_ZECTRIX_NIGHT_END_HOUR;
    sched_cfg.night_clock_interval_min = CONFIG_ZECTRIX_NIGHT_CLOCK_INTERVAL_MIN;
    sched_cfg.day_sync_interval_min =
        g_rtc.sync_interval_min > 0 ? g_rtc.sync_interval_min
                                    : CONFIG_ZECTRIX_SYNC_INTERVAL_MIN;
    sched_cfg.night_sync_interval_min = CONFIG_ZECTRIX_NIGHT_SYNC_INTERVAL_MIN;
    sched_cfg.full_refresh_every_partials = CONFIG_ZECTRIX_FULL_REFRESH_EVERY_PARTIALS;

    const bool is_night = rtc_valid &&
        zectrix::sched::IsNightHour(local_tm.tm_hour,
                                    sched_cfg.night_start_hour,
                                    sched_cfg.night_end_hour);

    const bool sync_due = force_sync || !rtc_valid ||
        (!skip_sync &&
         zectrix::sched::IsSyncDue(current_utc_epoch, g_rtc.last_sync_epoch,
                                   is_night, sched_cfg));

    const auto pwr_snap = power.ReadPowerSnapshot();
    zectrix::ui::DisplayState next_state = g_rtc.last_rendered;
    // Update displayed battery % on sync wakes, charging state change, or >=3% shift
    // so ±1% ADC jitter does not trigger unnecessary full refreshes every minute.
    const int pct_diff = std::abs(static_cast<int>(pwr_snap.battery_pct) -
                                  static_cast<int>(next_state.battery_pct));
    if (sync_due || !next_state.battery_valid ||
        (!pwr_snap.charging && pct_diff >= 3) ||
        next_state.charging != pwr_snap.charging ||
        next_state.charge_full != pwr_snap.charge_full ||
        next_state.usb_power != pwr_snap.usb_present) {
        next_state.battery_pct = pwr_snap.battery_pct;
        next_state.battery_mv = pwr_snap.battery_mv;
        next_state.battery_valid = pwr_snap.battery_valid;
        next_state.charging = pwr_snap.charging;
        next_state.charge_full = pwr_snap.charge_full;
        next_state.usb_power = pwr_snap.usb_present;
    }

    bool force_full_refresh =
        cold_boot || !g_rtc.has_rendered || force_sync || page_toggled ||
        (g_rtc.active_page != 0);

    if (sync_due) {
        zectrix::proto::SyncRequest req = {};
        req.seq = ++g_rtc.seq;
        req.battery_mv = pwr_snap.battery_mv;
        req.battery_pct = pwr_snap.battery_pct;
        req.charge_flags = BuildChargeFlags(pwr_snap);
        req.wake_reason = enter_away
                              ? zectrix::proto::kWakeButtonAway
                              : (cold_boot
                                     ? zectrix::proto::kWakeColdBoot
                                     : (wake_cause == ESP_SLEEP_WAKEUP_EXT1
                                            ? zectrix::proto::kWakeButtonSync
                                            : zectrix::proto::kWakePeriodic));
        req.error_flags = rtc_valid ? 0 : 1;
        req.fw_version_major_minor = zectrix::proto::PackFwVersion(kFwMajor, kFwMinor);
        zectrix::proto::FinalizeRequest(req);

        const auto sync = zectrix::net::SyncWithBridge(
            req, CONFIG_ZECTRIX_ESPNOW_PEER_MAC, CONFIG_ZECTRIX_ESPNOW_CHANNEL);

        if (sync.success) {
            const auto& r = sync.response;
            g_rtc.consecutive_sync_failures = 0;
            g_rtc.tz_offset_min = r.tz_offset_min;
            if (r.sync_interval_min >= 5) {
                g_rtc.sync_interval_min = r.sync_interval_min;
                sched_cfg.day_sync_interval_min = r.sync_interval_min;
            }

            if (r.unix_epoch > 1700000000U) {
                current_utc_epoch = r.unix_epoch;
                g_rtc.last_sync_epoch = r.unix_epoch;
                UtcEpochToLocalTm(r.unix_epoch, r.tz_offset_min, local_tm);
                power.WriteRtcTime(local_tm);
                rtc_valid = true;
            }

            next_state.indoor_temp_x10 = r.indoor_temp_x10;
            next_state.indoor_hum_x10 = r.indoor_hum_x10;
            next_state.outdoor_temp_x10 = r.outdoor_temp_x10;
            next_state.outdoor_hum_x10 = r.outdoor_hum_x10;
            next_state.feels_like_x10 = r.feels_like_x10;
            next_state.wind_speed_kmh = r.wind_speed_kmh;
            next_state.wind_gust_kmh = r.wind_gust_kmh;
            next_state.wind_dir_deg = r.wind_dir_deg;
            next_state.weather_code = static_cast<zectrix::proto::WeatherCode>(r.weather_code);
            next_state.next_sun_packed = r.next_sun_packed;
            std::memcpy(next_state.hourly, r.hourly, sizeof(next_state.hourly));
            std::memcpy(next_state.daily, r.daily, sizeof(next_state.daily));
            next_state.forecast_valid =
                (r.hourly[0].hour != zectrix::proto::kInvalidUint8) ||
                (r.daily[0].weekday != zectrix::proto::kInvalidUint8);
            next_state.sync_ok = true;
            next_state.has_synced = true;
            if (rtc_valid) {
                next_state.last_sync_hour = static_cast<uint8_t>(local_tm.tm_hour);
                next_state.last_sync_minute = static_cast<uint8_t>(local_tm.tm_min);
            }

            if ((r.cmd_flags & zectrix::proto::kCmdEnterOta) != 0) {
                ESP_LOGI(kTag, "HA switch requested OTA mode");
                zectrix::ota::RunOtaMode(power, epd, fw_str);
                force_full_refresh = true;
            } else if ((r.cmd_flags & zectrix::proto::kCmdEnterAway) != 0) {
                ESP_LOGI(kTag, "HA switch requested Away Mode");
                enter_away = true;
            }
        } else {
            ++g_rtc.consecutive_sync_failures;
            next_state.sync_ok = false;
            ESP_LOGW(kTag, "ESP-NOW sync failed (%u consecutive)",
                     static_cast<unsigned>(g_rtc.consecutive_sync_failures));
        }
    }

    // Update date/time & sync age fields in DisplayState.
    if (rtc_valid) {
        next_state.time_valid = true;
        next_state.year = static_cast<uint16_t>(local_tm.tm_year + 1900);
        next_state.month = static_cast<uint8_t>(local_tm.tm_mon + 1);
        next_state.day = static_cast<uint8_t>(local_tm.tm_mday);
        next_state.weekday = static_cast<uint8_t>(local_tm.tm_wday);
        next_state.hour = static_cast<uint8_t>(local_tm.tm_hour);
        next_state.minute = static_cast<uint8_t>(local_tm.tm_min);
        next_state.night_mode = zectrix::sched::IsNightHour(
            local_tm.tm_hour, sched_cfg.night_start_hour, sched_cfg.night_end_hour);
    }

    if (enter_away) {
        g_rtc.away_mode = true;
        g_rtc.active_page = 0;
        g_rtc.has_rendered = false;
        g_rtc.partials_since_full = 0;
        g_rtc.last_rendered = next_state;

        zectrix::ui::RenderAwayScreen(next_state, g_next_frame);
        if (zectrix_epd_power_on(epd) == ESP_OK) {
            const esp_err_t epd_err = zectrix_epd_refresh_full_1bpp(
                epd, g_next_frame, sizeof(g_next_frame));
            if (epd_err != ESP_OK) {
                ESP_LOGW(kTag, "Away EPD refresh warning: %s", esp_err_to_name(epd_err));
            } else {
                esp_ota_mark_app_valid_cancel_rollback();
            }
            zectrix_epd_power_off(epd);
        }
        zectrix_epd_del(epd);
        power.EnterAwaySleep();
    }

    const bool non_clock_changed =
        !g_rtc.has_rendered || NonClockStateChanged(g_rtc.last_rendered, next_state);
    const bool clock_changed =
        !g_rtc.has_rendered ||
        g_rtc.last_rendered.hour != next_state.hour ||
        g_rtc.last_rendered.minute != next_state.minute;

    const bool do_full = force_full_refresh ||
        zectrix::sched::NeedsFullRefresh(g_rtc.partials_since_full,
                                         non_clock_changed, sched_cfg);

    if (do_full || clock_changed) {
        if (g_rtc.active_page == 1) {
            zectrix::ui::RenderForecast(next_state, g_next_frame);
        } else if (g_rtc.active_page == 0) {
            zectrix::ui::RenderFull(next_state, g_next_frame);
        }
        if (zectrix_epd_power_on(epd) == ESP_OK) {
            esp_err_t epd_err = ESP_OK;
            if (do_full) {
                epd_err = zectrix_epd_refresh_full_1bpp(
                    epd, g_next_frame, sizeof(g_next_frame));
                if (epd_err == ESP_OK) {
                    g_rtc.partials_since_full = 0;
                    if (g_rtc.active_page == 0) {
                        g_rtc.has_rendered = true;
                    }
                }
            } else {
                const auto clock_rect = zectrix::ui::kClockPartialRect;
                const size_t patch_bytes =
                    static_cast<size_t>((clock_rect.width + 7) / 8) *
                    static_cast<size_t>(clock_rect.height);
                zectrix::ui::RenderFull(g_rtc.last_rendered, g_prev_frame);
                epd_err = zectrix_epd_restore_shadow_1bpp(
                    epd, g_prev_frame, sizeof(g_prev_frame));
                if (epd_err == ESP_OK &&
                    patch_bytes <= sizeof(g_partial_patch) &&
                    zectrix::ui::ExtractRect1bpp(
                        g_next_frame, clock_rect, g_partial_patch, patch_bytes)) {
                    const zectrix_epd_rect_t r = {
                        clock_rect.x,
                        clock_rect.y,
                        clock_rect.width,
                        clock_rect.height,
                    };
                    epd_err = zectrix_epd_refresh_partial_1bpp(
                        epd, &r, g_partial_patch, patch_bytes);
                    if (epd_err == ESP_OK) {
                        ++g_rtc.partials_since_full;
                    }
                }
            }
            if (epd_err != ESP_OK) {
                ESP_LOGW(kTag, "EPD refresh warning: %s", esp_err_to_name(epd_err));
            } else {
                g_rtc.last_rendered = next_state;
                esp_ota_mark_app_valid_cancel_rollback();
            }
            zectrix_epd_power_off(epd);
        }
    }

    zectrix_epd_del(epd);

    // Forecast screen auto-returns to Main clock after 30 seconds.
    uint32_t sleep_sec = 60;
    bool use_rtc_alarm = false;
    tm alarm_tm = {};
    if (g_rtc.active_page != 0) {
        sleep_sec = 30;
        use_rtc_alarm = false;
    } else if (rtc_valid) {
        sleep_sec = zectrix::sched::ComputeNextWakeSeconds(local_tm, sched_cfg, &alarm_tm);
        use_rtc_alarm = sleep_sec > 255;
    }

    power.EnterDeepSleep(sleep_sec, use_rtc_alarm, use_rtc_alarm ? &alarm_tm : nullptr);
}
