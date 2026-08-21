#include <string.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "esp_log.h"
#include "esp_http_client.h"
#include "esp_timer.h"
#include "publisher.h"
#include "wifi.h"
#include "config.h"

static const char *TAG = "publisher";

#define JSON_BUF_SIZE   1024

static char json_buf[JSON_BUF_SIZE];

esp_err_t publisher_init(void)
{
    return ESP_OK;
}

// ------------------------------------------------------------------
// Monta o payload.
// O campo "ts" e omitido: o backend carimba na chegada.
// Quando o SNTP entrar, basta incluir "ts" no bloco de reading.
// ------------------------------------------------------------------
int publisher_build_json(const inverter_data_t *d, char *out, size_t out_len)
{
    uint32_t uptime_s = (uint32_t)(esp_timer_get_time() / 1000000ULL);

    return snprintf(out, out_len,
        "{"
          "\"device\":{"
            "\"mac\":\"%s\","
            "\"fw\":\"%s\","
            "\"uptime_s\":%lu,"
            "\"rssi\":%d"
          "},"
          "\"inverter\":{"
            "\"manufacturer\":\"%s\","
            "\"model\":\"%s\","
            "\"serial\":\"%s\","
            "\"modbus_addr\":%u,"
            "\"safety_type\":%u"
          "},"
          "\"readings\":[{"
            "\"state\":%u,"
            "\"fault_code\":%u,"
            "\"warning_code\":%u,"
            "\"power_active_w\":%ld,"
            "\"power_apparent_va\":%ld,"
            "\"power_reactive_var\":%ld,"
            "\"pv\":["
              "{\"id\":1,\"voltage_v\":%.1f,\"current_a\":%.1f},"
              "{\"id\":2,\"voltage_v\":%.1f,\"current_a\":%.1f}"
            "],"
            "\"grid\":{"
              "\"voltage_v\":%.1f,"
              "\"current_a\":%.1f,"
              "\"frequency_hz\":%.2f"
            "},"
            "\"energy_total_kwh\":%.1f"
          "}]"
        "}",
        wifi_get_mac_str(),
        CFG_FW_VERSION,
        (unsigned long)uptime_s,
        wifi_get_rssi(),
        d->manufacturer,
        d->model,
        d->serial,
        d->modbus_addr,
        d->safety_type,
        d->state,
        d->fault_code,
        d->warning_code,
        (long)d->power_active_w,
        (long)d->power_apparent_va,
        (long)d->power_reactive_var,
        d->pv1_voltage_v, d->pv1_current_a,
        d->pv2_voltage_v, d->pv2_current_a,
        d->grid_voltage_v, d->grid_current_a, d->grid_frequency_hz,
        d->energy_total_kwh);
}

// ------------------------------------------------------------------
// POST
// ------------------------------------------------------------------
esp_err_t publisher_send(const inverter_data_t *d)
{
    if (!wifi_is_connected()) {
        ESP_LOGW(TAG, "sem rede, publicacao adiada");
        return ESP_ERR_INVALID_STATE;
    }

    int len = publisher_build_json(d, json_buf, sizeof(json_buf));
    if (len < 0 || len >= (int)sizeof(json_buf)) {
        ESP_LOGE(TAG, "payload nao coube no buffer (%d bytes)", len);
        return ESP_ERR_NO_MEM;
    }

    esp_http_client_config_t cfg = {
        .url            = CFG_API_URL,
        .method         = HTTP_METHOD_POST,
        .timeout_ms     = CFG_HTTP_TIMEOUT_MS,
        .disable_auto_redirect = false,
    };

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return ESP_FAIL;

    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_header(client, "X-API-Key", CFG_API_KEY);
    esp_http_client_set_post_field(client, json_buf, len);

    esp_err_t err = esp_http_client_perform(client);

    if (err == ESP_OK) {
        int status = esp_http_client_get_status_code(client);
        if (status >= 200 && status < 300) {
            ESP_LOGI(TAG, "publicado (%d bytes, HTTP %d)", len, status);
        } else {
            ESP_LOGW(TAG, "backend respondeu HTTP %d", status);
            err = ESP_FAIL;
        }
    } else {
        ESP_LOGW(TAG, "falha no POST: %s", esp_err_to_name(err));
    }

    esp_http_client_cleanup(client);
    return err;
}