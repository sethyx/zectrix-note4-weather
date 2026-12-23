#pragma once

#include "zectrix_epd.h"
#include "zectrix_power.h"

namespace zectrix::ota {

void RunOtaMode(zectrix::power::ZectrixPower& power,
                zectrix_epd_handle_t epd,
                const char* fw_version_str);

}  // namespace zectrix::ota
