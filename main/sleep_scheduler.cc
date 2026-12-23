#include "sleep_scheduler.h"

#include <algorithm>

namespace zectrix::sched {

bool IsNightHour(int hour, int night_start_hour, int night_end_hour) {
    if (night_start_hour == night_end_hour) {
        return false;
    }
    if (night_start_hour < night_end_hour) {
        return hour >= night_start_hour && hour < night_end_hour;
    }
    return hour >= night_start_hour || hour < night_end_hour;
}

uint32_t ComputeNextWakeSeconds(const tm& now_local,
                                const ScheduleConfig& cfg,
                                tm* out_alarm_tm) {
    const int sec = std::clamp(now_local.tm_sec, 0, 59);
    const int mins_today = std::clamp(now_local.tm_hour, 0, 23) * 60 +
                           std::clamp(now_local.tm_min, 0, 59);

    uint32_t delta_sec = 0;
    if (IsNightHour(now_local.tm_hour, cfg.night_start_hour, cfg.night_end_hour) &&
        cfg.night_clock_interval_min > 1) {
        const int interval = std::clamp<int>(cfg.night_clock_interval_min, 2, 60);
        int next_slot = ((mins_today / interval) + 1) * interval;

        // Do not overshoot night_end_hour:00 so daytime 1-minute ticks resume on time.
        int night_end_mins = cfg.night_end_hour * 60;
        if (cfg.night_end_hour <= now_local.tm_hour) {
            night_end_mins += 24 * 60;
        }
        if (night_end_mins > mins_today && next_slot > night_end_mins) {
            next_slot = night_end_mins;
        }
        const int raw_delta = (next_slot - mins_today) * 60 - sec;
        delta_sec = static_cast<uint32_t>(std::max(5, raw_delta));
    } else {
        const int raw_delta = 60 - sec;
        delta_sec = static_cast<uint32_t>(raw_delta < 5 ? raw_delta + 60 : raw_delta);
    }

    if (out_alarm_tm != nullptr) {
        tm base = now_local;
        base.tm_isdst = -1;
        time_t t = std::mktime(&base);
        if (t != static_cast<time_t>(-1)) {
            t += static_cast<time_t>(delta_sec);
            localtime_r(&t, out_alarm_tm);
        } else {
            *out_alarm_tm = now_local;
        }
    }

    return delta_sec;
}

bool IsSyncDue(uint32_t current_epoch,
               uint32_t last_sync_epoch,
               bool is_night,
               const ScheduleConfig& cfg) {
    if (last_sync_epoch == 0 || current_epoch == 0 || current_epoch <= last_sync_epoch) {
        return true;
    }
    if (is_night && cfg.night_sync_interval_min == 0) {
        return false;
    }
    const uint32_t interval_min = is_night ? cfg.night_sync_interval_min
                                           : cfg.day_sync_interval_min;
    const uint32_t interval_sec = std::max<uint32_t>(1, interval_min) * 60U;
    // Allow 10s early tolerance so a wake aligned to :00 doesn't wait an extra 30 min.
    return (current_epoch - last_sync_epoch + 10U) >= interval_sec;
}

bool NeedsFullRefresh(uint32_t partials_since_full,
                      bool non_clock_content_changed,
                      const ScheduleConfig& cfg) {
    if (non_clock_content_changed) {
        return true;
    }
    return partials_since_full >= cfg.full_refresh_every_partials;
}

}  // namespace zectrix::sched
