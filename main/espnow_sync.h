#pragma once

#include <cstdint>

#include "zectrix_protocol.h"

namespace zectrix::net {

struct EspNowResult {
    bool success = false;
    int8_t rssi_dbm = 0;
    proto::SyncResponse response = {};
};

bool ParseMacString(const char* mac_str, uint8_t out_mac[6]);

EspNowResult SyncWithBridge(const proto::SyncRequest& request,
                            const char* peer_mac_str,
                            uint8_t wifi_channel);

}  // namespace zectrix::net
