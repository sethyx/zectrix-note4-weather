#pragma once

#include <cstdint>
#include <ctime>

namespace zectrix::sched {

struct ScheduleConfig {
    uint8_t night_start_hour = 0;
    uint8_t night_end_hour = 6;
    uint8_t night_clock_interval_min = 15;
    uint16_t day_sync_interval_min = 30;
    uint16_t night_sync_interval_min = 60;
    uint16_t full_refresh_every_partials = 60;
};

bool IsNightHour(int hour, int night_start_hour, int night_end_hour);

uint32_t ComputeNextWakeSeconds(const tm& now_local,
                                const ScheduleConfig& cfg,
                                tm* out_alarm_tm = nullptr);

bool IsSyncDue(uint32_t current_epoch,
               uint32_t last_sync_epoch,
               bool is_night,
               const ScheduleConfig& cfg);

bool NeedsFullRefresh(uint32_t partials_since_full,
                      bool non_clock_content_changed,
                      const ScheduleConfig& cfg);

}  // namespace zectrix::sched
