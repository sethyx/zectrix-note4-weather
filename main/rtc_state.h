#pragma once

#include <cstdint>

#include "zectrix_ui.h"

namespace zectrix::app {

inline constexpr uint32_t kRtcStateMagic = 0x5A345357;  // "Z4SW"

struct PersistentRtcState {
    uint32_t magic;
    bool has_rendered;
    uint8_t seq;
    uint8_t active_page;  // 0 = Main, 1 = Forecast
    bool away_mode;
    uint8_t sync_interval_min;
    uint8_t night_clock_interval_min;
    uint8_t consecutive_sync_failures;
    uint32_t partials_since_full;
    uint32_t last_sync_epoch;
    int16_t tz_offset_min;
    ui::DisplayState last_rendered;
};

}  // namespace zectrix::app
