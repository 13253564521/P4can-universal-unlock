#include "monitor.h"
#include <atomic>
#include <inttypes.h>
#include "esp_app_desc.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_netif.h"
#include "esp_psram.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace {
extern const char page[] asm("_binary_dashboard_html_start");
std::atomic<const char *> webStatus{"@WEB,STARTING\n"};
char finalStatus[96];

esp_err_t stats(httpd_req_t *req) {
    char json[480];
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    snprintf(json, sizeof(json), "{\"fwVersion\":\"%s\",\"chipModel\":\"ESP32-P4\",\"mode\":\"LISTEN_ONLY\","
             "\"uptimeS\":%" PRIi64 ",\"psramSize\":%zu,\"buses\":[", esp_app_get_description()->version,
             esp_timer_get_time() / 1000000, esp_psram_get_size());
    esp_err_t err = httpd_resp_sendstr_chunk(req, json);
    for (unsigned i = 0; err == ESP_OK && i < busCount; ++i) {
        const auto b = busReport(i);
        char latest[110] = "null";
        if (b.received) {
            char data[17]{};
            if (!(b.latest.flags & 2)) {
                for (unsigned j = 0; j < b.latest.dlc; ++j)
                    snprintf(data + j * 2, 3, "%02X", b.latest.data[j]);
            }
            snprintf(latest, sizeof(latest), "{\"id\":%" PRIu32 ",\"flags\":%u,\"dlc\":%u,\"data\":\"%s\"}",
                     b.latest.id, b.latest.flags, b.latest.dlc, data);
        }
        snprintf(json, sizeof(json), "%s{\"bus\":%u,\"rxPin\":%d,\"bitrate\":500000,\"rx\":%" PRIu64
                 ",\"state\":%u,\"tec\":%u,\"rec\":%u,\"busErrors\":%" PRIu32
                 ",\"rxMissed\":%" PRIu32 ",\"rxOverrun\":%" PRIu32 ",\"latest\":%s}",
                 i ? "," : "", i + 1, b.rxPin, b.received, (unsigned)b.status.state, b.status.tx_error_count,
                 b.status.rx_error_count, b.record.bus_err_num, b.missed, b.overruns, latest);
        err = httpd_resp_sendstr_chunk(req, json);
    }
    if (err == ESP_OK) err = httpd_resp_sendstr_chunk(req, "]}");
    if (err == ESP_OK) err = httpd_resp_sendstr_chunk(req, nullptr);
    return err;
}

esp_err_t home(httpd_req_t *req) {
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_sendstr(req, page);
}

esp_err_t openDashboard(char *ssid, size_t capacity) {
    // Use RAM for the AP configuration. Prior device credentials are never served.
    ESP_RETURN_ON_ERROR(esp_netif_init(), "dashboard", "netif");
    ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), "dashboard", "event loop");
    if (!esp_netif_create_default_wifi_ap()) return ESP_ERR_NO_MEM;
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    init.nvs_enable = false;
    ESP_RETURN_ON_ERROR(esp_wifi_init(&init), "dashboard", "hosted Wi-Fi");
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), "dashboard", "storage");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_AP), "dashboard", "AP mode");
    uint8_t mac[6];
    ESP_RETURN_ON_ERROR(esp_wifi_get_mac(WIFI_IF_AP, mac), "dashboard", "AP MAC");
    snprintf(ssid, capacity, "P4-CAN-%02X%02X", mac[4], mac[5]);
    wifi_config_t cfg{};
    snprintf((char *)cfg.ap.ssid, sizeof(cfg.ap.ssid), "%s", ssid);
    memcpy(cfg.ap.password, "12345678", 8); // Original project's default AP credentials
    cfg.ap.channel = 1;
    cfg.ap.max_connection = 4;
    cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_AP, &cfg), "dashboard", "AP config");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), "dashboard", "AP start");
    httpd_config_t http = HTTPD_DEFAULT_CONFIG();
    http.lru_purge_enable = true;
    httpd_handle_t server;
    ESP_RETURN_ON_ERROR(httpd_start(&server, &http), "dashboard", "HTTP start");
    httpd_uri_t route{};
    route.uri = "/";
    route.method = HTTP_GET;
    route.handler = home;
    esp_err_t err = httpd_register_uri_handler(server, &route);
    if (err == ESP_OK) {
        route.uri = "/api/system/stats";
        route.handler = stats;
        err = httpd_register_uri_handler(server, &route);
    }
    if (err != ESP_OK) httpd_stop(server);
    return err;
}

void dashboardTask(void *) {
    char ssid[24]{};
    const esp_err_t err = openDashboard(ssid, sizeof(ssid));
    if (err == ESP_OK) snprintf(finalStatus, sizeof(finalStatus), "@WEB,READY,%s,192.168.4.1\n", ssid);
    else snprintf(finalStatus, sizeof(finalStatus), "@WEB,ERROR,%s\n", esp_err_to_name(err));
    webStatus.store(finalStatus);
    vTaskDelete(nullptr);
}
}

const char *dashboardState() { return webStatus.load(); }

void startDashboard() {
    if (xTaskCreate(dashboardTask, "diagnostic_http", 6144, nullptr, 4, nullptr) != pdPASS)
        webStatus.store("@WEB,ERROR,no_task_memory\n");
}
