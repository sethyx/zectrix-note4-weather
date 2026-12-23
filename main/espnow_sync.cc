#include "espnow_sync.h"

#include <cstdio>
#include <cstring>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_now.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

namespace zectrix::net {

namespace {

constexpr char kTag[] = "espnow_sync";
constexpr int kMaxAttempts = 5;
constexpr TickType_t kReplyTimeout = pdMS_TO_TICKS(250);

struct RxContext {
    SemaphoreHandle_t sem = nullptr;
    uint8_t expected_seq = 0;
    uint8_t peer_mac[6] = {};
    bool got_valid = false;
    int8_t rssi_dbm = 0;
    proto::SyncResponse response = {};
};

RxContext* g_rx = nullptr;

void OnEspNowRecv(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
    if (g_rx == nullptr || info == nullptr || data == nullptr || len <= 0) {
        return;
    }
    if (std::memcmp(info->src_addr, g_rx->peer_mac, 6) != 0) {
        ESP_LOGW(kTag, "ignoring ESP-NOW packet from %02X:%02X:%02X:%02X:%02X:%02X",
                 info->src_addr[0], info->src_addr[1], info->src_addr[2],
                 info->src_addr[3], info->src_addr[4], info->src_addr[5]);
        return;
    }
    proto::SyncResponse parsed = {};
    if (!proto::ValidateResponse(data, static_cast<size_t>(len), parsed)) {
        ESP_LOGW(kTag, "dropped invalid ESP-NOW response (len=%d)", len);
        return;
    }
    if (parsed.seq != g_rx->expected_seq) {
        ESP_LOGW(kTag, "seq mismatch got=%u expected=%u", parsed.seq, g_rx->expected_seq);
        return;
    }
    g_rx->response = parsed;
    if (info->rx_ctrl != nullptr) {
        g_rx->rssi_dbm = info->rx_ctrl->rssi;
    }
    g_rx->got_valid = true;
    xSemaphoreGive(g_rx->sem);
}

void EnsureNetifAndLoop() {
    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(kTag, "esp_netif_init: %s", esp_err_to_name(err));
    }
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(kTag, "esp_event_loop_create_default: %s", esp_err_to_name(err));
    }
}

}  // namespace

bool ParseMacString(const char* mac_str, uint8_t out_mac[6]) {
    if (mac_str == nullptr || out_mac == nullptr) {
        return false;
    }
    unsigned int b[6] = {};
    if (std::sscanf(mac_str, "%x:%x:%x:%x:%x:%x",
                    &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) != 6) {
        return false;
    }
    for (int i = 0; i < 6; ++i) {
        if (b[i] > 0xFF) {
            return false;
        }
        out_mac[i] = static_cast<uint8_t>(b[i]);
    }
    return true;
}

EspNowResult SyncWithBridge(const proto::SyncRequest& request,
                            const char* peer_mac_str,
                            uint8_t wifi_channel) {
    EspNowResult result;
    uint8_t peer_mac[6] = {};
    if (!ParseMacString(peer_mac_str, peer_mac)) {
        ESP_LOGE(kTag, "invalid peer MAC '%s'", peer_mac_str ? peer_mac_str : "(null)");
        return result;
    }

    EnsureNetifAndLoop();

    wifi_init_config_t wifi_cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_wifi_init(&wifi_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "esp_wifi_init failed: %s", esp_err_to_name(err));
        return result;
    }

    auto cleanup_wifi = [&]() {
        esp_now_unregister_recv_cb();
        esp_now_deinit();
        esp_wifi_stop();
        esp_wifi_deinit();
    };

    if (esp_wifi_set_storage(WIFI_STORAGE_RAM) != ESP_OK ||
        esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK ||
        esp_wifi_start() != ESP_OK ||
        esp_wifi_set_channel(wifi_channel, WIFI_SECOND_CHAN_NONE) != ESP_OK) {
        ESP_LOGE(kTag, "Wi-Fi setup for ESP-NOW failed");
        cleanup_wifi();
        return result;
    }
    esp_wifi_set_max_tx_power(80);  // 20 dBm (0.25 dBm units)

    if (esp_now_init() != ESP_OK) {
        ESP_LOGE(kTag, "esp_now_init failed");
        cleanup_wifi();
        return result;
    }

    esp_now_peer_info_t peer = {};
    std::memcpy(peer.peer_addr, peer_mac, 6);
    peer.channel = wifi_channel;
    peer.ifidx = WIFI_IF_STA;
    peer.encrypt = false;
    if (esp_now_add_peer(&peer) != ESP_OK) {
        ESP_LOGE(kTag, "esp_now_add_peer failed");
        cleanup_wifi();
        return result;
    }

    RxContext rx_ctx;
    rx_ctx.sem = xSemaphoreCreateBinary();
    rx_ctx.expected_seq = request.seq;
    std::memcpy(rx_ctx.peer_mac, peer_mac, 6);
    if (rx_ctx.sem == nullptr) {
        cleanup_wifi();
        return result;
    }

    g_rx = &rx_ctx;
    esp_now_register_recv_cb(OnEspNowRecv);

    ESP_LOGI(kTag, "syncing with %s on ch %u (seq=%u)",
             peer_mac_str, static_cast<unsigned>(wifi_channel),
             static_cast<unsigned>(request.seq));

    for (int attempt = 1; attempt <= kMaxAttempts; ++attempt) {
        rx_ctx.got_valid = false;
        err = esp_now_send(peer_mac,
                           reinterpret_cast<const uint8_t*>(&request),
                           sizeof(request));
        if (err != ESP_OK) {
            ESP_LOGW(kTag, "esp_now_send attempt %d failed: %s",
                     attempt, esp_err_to_name(err));
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        if (xSemaphoreTake(rx_ctx.sem, kReplyTimeout) == pdTRUE && rx_ctx.got_valid) {
            result.success = true;
            result.rssi_dbm = rx_ctx.rssi_dbm;
            result.response = rx_ctx.response;
            ESP_LOGI(kTag, "sync ok on attempt %d (rssi=%d dBm)",
                     attempt, static_cast<int>(result.rssi_dbm));
            break;
        }
        ESP_LOGW(kTag, "attempt %d timed out waiting for C3 reply", attempt);
    }

    g_rx = nullptr;
    vSemaphoreDelete(rx_ctx.sem);
    cleanup_wifi();
    return result;
}

}  // namespace zectrix::net
