#include "ota_server.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "mdns.h"
#include "sdkconfig.h"
#include "zectrix_ui.h"

namespace zectrix::ota {

namespace {

constexpr char kTag[] = "ota_server";
constexpr EventBits_t kWifiConnectedBit = BIT0;
constexpr EventBits_t kWifiFailedBit = BIT1;

constexpr const char kUploadHtml[] = R"HTML(<!doctype html>
<html>
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Zectrix Note4 OTA</title>
<style>
  body { font-family: -apple-system, sans-serif; max-width: 460px; margin: 40px auto; padding: 0 16px; }
  h1 { font-size: 20px; }
  .box { border: 1px solid #ccc; border-radius: 8px; padding: 16px; }
  button { margin-top: 12px; padding: 10px 18px; font-size: 15px; cursor: pointer; }
  progress { width: 100%; height: 20px; margin-top: 12px; display: none; }
  #msg { margin-top: 10px; font-size: 14px; }
</style>
</head>
<body>
  <h1>Zectrix Note4 Firmware Update</h1>
  <div class="box">
    <input id="fw" type="file" accept=".bin"><br>
    <button onclick="upload()">Upload &amp; Flash</button>
    <progress id="prog" value="0" max="100"></progress>
    <div id="msg"></div>
  </div>
<script>
function upload() {
  const f = document.getElementById('fw').files[0];
  if (!f) { document.getElementById('msg').textContent = 'Select a .bin file first.'; return; }
  const prog = document.getElementById('prog');
  const msg = document.getElementById('msg');
  prog.style.display = 'block';
  const xhr = new XMLHttpRequest();
  xhr.open('POST', '/ota', true);
  xhr.upload.onprogress = e => {
    if (e.lengthComputable) prog.value = Math.round((e.loaded / e.total) * 100);
  };
  xhr.onload = () => { msg.textContent = xhr.responseText || ('HTTP ' + xhr.status); };
  xhr.onerror = () => { msg.textContent = 'Upload error'; };
  xhr.send(f);
}
</script>
</body>
</html>)HTML";

struct OtaContext {
    zectrix::power::ZectrixPower* power = nullptr;
    zectrix_epd_handle_t epd = nullptr;
    ui::OtaScreenState screen = {};
    EventGroupHandle_t wifi_events = nullptr;
    int retry_count = 0;
    volatile int64_t last_activity_us = 0;
    volatile bool ota_in_progress = false;
    volatile bool reboot_requested = false;
};

void RenderOtaFrame(zectrix_epd_handle_t epd, const ui::OtaScreenState& screen) {
    static uint8_t frame[ui::kFrameBytes];
    ui::RenderOtaScreen(screen, frame);
    if (zectrix_epd_power_on(epd) == ESP_OK) {
        zectrix_epd_refresh_full_1bpp(epd, frame, sizeof(frame));
        zectrix_epd_power_off(epd);
    }
}

void WifiEventHandler(void* arg,
                      esp_event_base_t event_base,
                      int32_t event_id,
                      void* event_data) {
    auto* ctx = static_cast<OtaContext*>(arg);
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        if (ctx->retry_count < 6) {
            ++ctx->retry_count;
            esp_wifi_connect();
        } else {
            xEventGroupSetBits(ctx->wifi_events, kWifiFailedBit);
        }
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        auto* event = static_cast<ip_event_got_ip_t*>(event_data);
        std::snprintf(ctx->screen.ip_addr, sizeof(ctx->screen.ip_addr), IPSTR,
                      IP2STR(&event->ip_info.ip));
        ctx->retry_count = 0;
        xEventGroupSetBits(ctx->wifi_events, kWifiConnectedBit);
    }
}

esp_err_t RootGetHandler(httpd_req_t* req) {
    auto* ctx = static_cast<OtaContext*>(req->user_ctx);
    ctx->last_activity_us = esp_timer_get_time();
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_send(req, kUploadHtml, HTTPD_RESP_USE_STRLEN);
}

esp_err_t OtaPostHandler(httpd_req_t* req) {
    auto* ctx = static_cast<OtaContext*>(req->user_ctx);
    ctx->last_activity_us = esp_timer_get_time();
    ctx->ota_in_progress = true;
    ESP_LOGI(kTag, "OTA POST received: %d bytes", req->content_len);

    const esp_partition_t* update_part = esp_ota_get_next_update_partition(nullptr);
    if (update_part == nullptr) {
        ctx->ota_in_progress = false;
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "No OTA partition");
        return ESP_FAIL;
    }

    if (req->content_len <= 0 || req->content_len > static_cast<int>(update_part->size)) {
        ctx->ota_in_progress = false;
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid firmware size");
        return ESP_FAIL;
    }

    esp_ota_handle_t ota_handle = 0;
    esp_err_t err = esp_ota_begin(update_part, OTA_WITH_SEQUENTIAL_WRITES, &ota_handle);
    if (err != ESP_OK) {
        ctx->ota_in_progress = false;
        ESP_LOGE(kTag, "esp_ota_begin failed: %s", esp_err_to_name(err));
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OTA begin failed");
        return ESP_FAIL;
    }

    static char buf[4096];
    int remaining = req->content_len;
    int next_log_pct = 25;
    int timeout_count = 0;
    while (remaining > 0) {
        const int to_read = std::min<int>(remaining, sizeof(buf));
        const int received = httpd_req_recv(req, buf, to_read);
        if (received <= 0) {
            if (received == HTTPD_SOCK_ERR_TIMEOUT && timeout_count < 3) {
                ++timeout_count;
                continue;
            }
            esp_ota_abort(ota_handle);
            ctx->ota_in_progress = false;
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Receive failed");
            return ESP_FAIL;
        }
        timeout_count = 0;
        err = esp_ota_write(ota_handle, buf, static_cast<size_t>(received));
        if (err != ESP_OK) {
            esp_ota_abort(ota_handle);
            ctx->ota_in_progress = false;
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Flash write failed");
            return ESP_FAIL;
        }
        remaining -= received;
        ctx->last_activity_us = esp_timer_get_time();

        const int pct = static_cast<int>(
            (static_cast<int64_t>(req->content_len - remaining) * 100) / req->content_len);
        if (pct >= next_log_pct) {
            ESP_LOGI(kTag, "OTA progress: %d%%", pct);
            next_log_pct += 25;
        }
    }

    err = esp_ota_end(ota_handle);
    if (err == ESP_OK) {
        err = esp_ota_set_boot_partition(update_part);
    }
    ctx->ota_in_progress = false;

    if (err != ESP_OK) {
        ESP_LOGE(kTag, "OTA finalize failed: %s", esp_err_to_name(err));
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OTA verify failed");
        return ESP_FAIL;
    }

    std::snprintf(ctx->screen.status_line, sizeof(ctx->screen.status_line),
                  "Update complete - rebooting");
    ctx->screen.progress_pct = 100;

    httpd_resp_set_type(req, "text/plain");
    httpd_resp_sendstr(req, "OTA OK, rebooting...");

    ctx->reboot_requested = true;
    return ESP_OK;
}

}  // namespace

void RunOtaMode(zectrix::power::ZectrixPower& power,
                zectrix_epd_handle_t epd,
                const char* fw_version_str) {
    OtaContext ctx;
    ctx.power = &power;
    ctx.epd = epd;
    ctx.wifi_events = xEventGroupCreate();
    ctx.last_activity_us = esp_timer_get_time();

    const auto snap = power.ReadPowerSnapshot();
    ctx.screen.battery_pct = snap.battery_pct;
    ctx.screen.battery_valid = snap.battery_valid;
    ctx.screen.charging = snap.charging;
    ctx.screen.charge_full = snap.charge_full;
    std::snprintf(ctx.screen.hostname, sizeof(ctx.screen.hostname), "%s.local",
                  CONFIG_ZECTRIX_MDNS_HOSTNAME);
    std::snprintf(ctx.screen.fw_version, sizeof(ctx.screen.fw_version), "%s",
                  fw_version_str ? fw_version_str : "v1.0");
    std::snprintf(ctx.screen.status_line, sizeof(ctx.screen.status_line),
                  "Connecting to Wi-Fi...");
    RenderOtaFrame(epd, ctx.screen);

    esp_netif_init();
    esp_err_t loop_err = esp_event_loop_create_default();
    if (loop_err != ESP_OK && loop_err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(kTag, "event loop: %s", esp_err_to_name(loop_err));
    }
    esp_netif_t* netif = esp_netif_create_default_wifi_sta();

    wifi_init_config_t wifi_cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&wifi_cfg));

    esp_event_handler_instance_t wifi_any = nullptr;
    esp_event_handler_instance_t got_ip = nullptr;
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &WifiEventHandler, &ctx, &wifi_any));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &WifiEventHandler, &ctx, &got_ip));

    wifi_config_t sta_cfg = {};
    std::snprintf(reinterpret_cast<char*>(sta_cfg.sta.ssid),
                  sizeof(sta_cfg.sta.ssid), "%s", CONFIG_ZECTRIX_WIFI_SSID);
    std::snprintf(reinterpret_cast<char*>(sta_cfg.sta.password),
                  sizeof(sta_cfg.sta.password), "%s", CONFIG_ZECTRIX_WIFI_PASSWORD);
    sta_cfg.sta.threshold.authmode =
        std::strlen(CONFIG_ZECTRIX_WIFI_PASSWORD) > 0 ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_set_ps(WIFI_PS_NONE);

    // Wait briefly if user is still releasing the OK button used to enter OTA mode.
    while (power.IsOkButtonPressed()) {
        vTaskDelay(pdMS_TO_TICKS(50));
    }

    const EventBits_t bits = xEventGroupWaitBits(
        ctx.wifi_events, kWifiConnectedBit | kWifiFailedBit,
        pdFALSE, pdFALSE, pdMS_TO_TICKS(15000));

    httpd_handle_t server = nullptr;
    bool mdns_started = false;

    if ((bits & kWifiConnectedBit) != 0) {
        if (mdns_init() == ESP_OK) {
            mdns_hostname_set(CONFIG_ZECTRIX_MDNS_HOSTNAME);
            mdns_instance_name_set("Zectrix Note4 Weather Clock");
            mdns_service_add(nullptr, "_http", "_tcp", 80, nullptr, 0);
            mdns_started = true;
        }

        httpd_config_t http_cfg = HTTPD_DEFAULT_CONFIG();
        http_cfg.stack_size = 8192;
        http_cfg.recv_wait_timeout = 10;
        http_cfg.send_wait_timeout = 10;
        if (httpd_start(&server, &http_cfg) == ESP_OK) {
            httpd_uri_t root = {
                .uri = "/",
                .method = HTTP_GET,
                .handler = RootGetHandler,
                .user_ctx = &ctx,
            };
            httpd_uri_t ota = {
                .uri = "/ota",
                .method = HTTP_POST,
                .handler = OtaPostHandler,
                .user_ctx = &ctx,
            };
            httpd_register_uri_handler(server, &root);
            httpd_register_uri_handler(server, &ota);

            std::snprintf(ctx.screen.status_line, sizeof(ctx.screen.status_line),
                          "Ready for firmware upload");
            RenderOtaFrame(epd, ctx.screen);
            ESP_LOGI(kTag, "OTA server listening on http://%s/ota (http://%s.local/ota)",
                     ctx.screen.ip_addr, CONFIG_ZECTRIX_MDNS_HOSTNAME);
        } else {
            std::snprintf(ctx.screen.status_line, sizeof(ctx.screen.status_line),
                          "HTTP server failed");
            RenderOtaFrame(epd, ctx.screen);
        }

        ctx.last_activity_us = esp_timer_get_time();
        const int64_t timeout_us = static_cast<int64_t>(CONFIG_ZECTRIX_OTA_TIMEOUT_SEC) * 1000000LL;
        bool led_on = false;
        while (!ctx.reboot_requested) {
            if (!ctx.ota_in_progress &&
                (esp_timer_get_time() - ctx.last_activity_us) >= timeout_us) {
                ESP_LOGI(kTag, "OTA mode timed out after %ds", CONFIG_ZECTRIX_OTA_TIMEOUT_SEC);
                break;
            }
            if (!ctx.ota_in_progress && power.WaitOkButtonHeldMs(200)) {
                ESP_LOGI(kTag, "OTA mode cancelled by OK button");
                vTaskDelay(pdMS_TO_TICKS(300));
                break;
            }
            led_on = !led_on;
            power.SetPowerLed(led_on);
            vTaskDelay(pdMS_TO_TICKS(500));
        }

        if (ctx.reboot_requested) {
            RenderOtaFrame(epd, ctx.screen);
        }
    } else {
        std::snprintf(ctx.screen.status_line, sizeof(ctx.screen.status_line),
                      "Wi-Fi failed - returning");
        RenderOtaFrame(epd, ctx.screen);
        vTaskDelay(pdMS_TO_TICKS(2000));
    }

    ESP_LOGI(kTag, "OTA mode exiting (reboot=%d)", ctx.reboot_requested ? 1 : 0);

    power.SetPowerLed(false);
    if (server != nullptr) {
        httpd_stop(server);
    }
    if (mdns_started) {
        mdns_free();
    }
    esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_any);
    esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, got_ip);
    esp_wifi_stop();
    esp_wifi_deinit();
    if (netif != nullptr) {
        esp_netif_destroy_default_wifi(netif);
    }
    vEventGroupDelete(ctx.wifi_events);

    if (ctx.reboot_requested) {
        vTaskDelay(pdMS_TO_TICKS(300));
        esp_restart();
    }
}

}  // namespace zectrix::ota
