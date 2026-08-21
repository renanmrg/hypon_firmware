#include <string.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "nvs_flash.h"
#include "wifi.h"
#include "provisioning.h"
#include "config.h"

static const char *TAG = "wifi";

#define WIFI_CONNECTED_BIT  BIT0

static EventGroupHandle_t wifi_events;
static char     mac_str[18];
static uint32_t retry_delay_ms = CFG_WIFI_RETRY_MIN_MS;
static bool     connected      = false;
static uint32_t auth_failures  = 0;

// ------------------------------------------------------------------
// Motivos de desconexao que indicam credencial errada
// ------------------------------------------------------------------
static bool is_auth_failure(uint8_t reason)
{
    switch (reason) {
        case WIFI_REASON_AUTH_EXPIRE:               // 2
        case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:    // 15
        case WIFI_REASON_HANDSHAKE_TIMEOUT:         // 204
        case WIFI_REASON_AUTH_FAIL:                 // 202
            return true;
        default:
            return false;
    }
}

// ------------------------------------------------------------------
// Reconexao com backoff
// ------------------------------------------------------------------
static void reconnect_task(void *arg)
{
    uint32_t delay = (uint32_t)(uintptr_t)arg;
    vTaskDelay(pdMS_TO_TICKS(delay));
    esp_wifi_connect();
    vTaskDelete(NULL);
}

static void schedule_reconnect(void)
{
    xTaskCreate(reconnect_task, "wifi_retry", 2048,
                (void *)(uintptr_t)retry_delay_ms, 3, NULL);

    retry_delay_ms *= 2;
    if (retry_delay_ms > CFG_WIFI_RETRY_MAX_MS)
        retry_delay_ms = CFG_WIFI_RETRY_MAX_MS;
}

// ------------------------------------------------------------------
// Eventos
// ------------------------------------------------------------------
static void event_handler(void *arg, esp_event_base_t base,
                          int32_t id, void *event_data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();

    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        connected = false;
        xEventGroupClearBits(wifi_events, WIFI_CONNECTED_BIT);

        wifi_event_sta_disconnected_t *d = event_data;

        if (is_auth_failure(d->reason)) {
            auth_failures++;
            ESP_LOGW(TAG, "falha de autenticacao (motivo %d), %lu de %d",
                     d->reason, (unsigned long)auth_failures,
                     CFG_AUTH_FAIL_LIMIT);

            if (auth_failures >= CFG_AUTH_FAIL_LIMIT) {
                ESP_LOGE(TAG, "senha provavelmente incorreta, "
                              "apagando credenciais e reiniciando");
                prov_erase_creds();
                vTaskDelay(pdMS_TO_TICKS(500));
                esp_restart();
            }
        } else {
            ESP_LOGW(TAG, "desconectado (motivo %d)", d->reason);
        }

        // Nao tenta reconectar enquanto o AP de configuracao esta no ar
        if (!prov_ap_is_running()) schedule_reconnect();

    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = event_data;
        ESP_LOGI(TAG, "conectado, IP " IPSTR, IP2STR(&e->ip_info.ip));

        connected      = true;
        retry_delay_ms = CFG_WIFI_RETRY_MIN_MS;
        auth_failures  = 0;
        xEventGroupSetBits(wifi_events, WIFI_CONNECTED_BIT);
    }
}

// ------------------------------------------------------------------
// Init
// ------------------------------------------------------------------
esp_err_t wifi_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES ||
        err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    if (err != ESP_OK) return err;

    wifi_events = xEventGroupCreate();
    if (!wifi_events) return ESP_ERR_NO_MEM;

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &event_handler, NULL, NULL));

    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(mac_str, sizeof(mac_str), "%02x:%02x:%02x:%02x:%02x:%02x",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    prov_creds_t creds;
    if (prov_load_creds(&creds) == ESP_OK && creds.ssid[0]) {
        // Ha credenciais salvas: modo STA normal
        wifi_config_t wc = { 0 };
        strlcpy((char *)wc.sta.ssid, creds.ssid, sizeof(wc.sta.ssid));
        strlcpy((char *)wc.sta.password, creds.pass, sizeof(wc.sta.password));

        ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
        ESP_ERROR_CHECK(esp_wifi_start());

        ESP_LOGI(TAG, "conectando em '%s' (MAC %s)", creds.ssid, mac_str);
    } else {
        // Sem credenciais: sobe o AP de configuracao
        ESP_LOGW(TAG, "sem credenciais salvas, iniciando modo de configuracao");
        ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
        ESP_ERROR_CHECK(esp_wifi_start());
        prov_start_ap();
    }

    return ESP_OK;
}

bool wifi_is_connected(void) { return connected; }

bool wifi_wait_connected(uint32_t timeout_ms)
{
    TickType_t ticks = (timeout_ms == 0) ? portMAX_DELAY
                                         : pdMS_TO_TICKS(timeout_ms);
    EventBits_t bits = xEventGroupWaitBits(wifi_events, WIFI_CONNECTED_BIT,
                                           pdFALSE, pdTRUE, ticks);
    return (bits & WIFI_CONNECTED_BIT) != 0;
}

int8_t wifi_get_rssi(void)
{
    if (!connected) return 0;
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) return ap.rssi;
    return 0;
}

const char *wifi_get_mac_str(void) { return mac_str; }