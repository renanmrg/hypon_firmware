#include <string.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_wifi.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_http_server.h"
#include "esp_netif.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "driver/gpio.h"
#include "provisioning.h"
#include "config.h"

static const char *TAG = "prov";

#define NVS_NAMESPACE   "wifi_cfg"
#define NVS_KEY_SSID    "ssid"
#define NVS_KEY_PASS    "pass"

static httpd_handle_t   server;
static esp_netif_t     *ap_netif;
static bool             ap_running;

// ------------------------------------------------------------------
// NVS
// ------------------------------------------------------------------
esp_err_t prov_load_creds(prov_creds_t *out)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &h);
    if (err != ESP_OK) return err;

    size_t len = sizeof(out->ssid);
    err = nvs_get_str(h, NVS_KEY_SSID, out->ssid, &len);
    if (err != ESP_OK) { nvs_close(h); return err; }

    len = sizeof(out->pass);
    err = nvs_get_str(h, NVS_KEY_PASS, out->pass, &len);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        out->pass[0] = '\0';    // rede aberta
        err = ESP_OK;
    }

    nvs_close(h);
    return err;
}

esp_err_t prov_save_creds(const char *ssid, const char *pass)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;

    err = nvs_set_str(h, NVS_KEY_SSID, ssid);
    if (err == ESP_OK) err = nvs_set_str(h, NVS_KEY_PASS, pass ? pass : "");
    if (err == ESP_OK) err = nvs_commit(h);

    nvs_close(h);

    if (err == ESP_OK) ESP_LOGI(TAG, "credenciais salvas para SSID '%s'", ssid);
    return err;
}

esp_err_t prov_erase_creds(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;

    nvs_erase_key(h, NVS_KEY_SSID);
    nvs_erase_key(h, NVS_KEY_PASS);
    err = nvs_commit(h);
    nvs_close(h);

    ESP_LOGW(TAG, "credenciais apagadas");
    return err;
}

bool prov_has_creds(void)
{
    prov_creds_t c;
    return prov_load_creds(&c) == ESP_OK && c.ssid[0] != '\0';
}

// ------------------------------------------------------------------
// Pagina de configuracao
// ------------------------------------------------------------------
static const char PAGE_HTML[] =
"<!DOCTYPE html><html lang=\"pt-BR\"><head>"
"<meta charset=\"utf-8\">"
"<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
"<title>Configurar Wi-Fi</title><style>"
"*{box-sizing:border-box}"
"body{font-family:system-ui,-apple-system,sans-serif;margin:0;padding:24px;"
"background:#0f1720;color:#e6edf3}"
".card{max-width:420px;margin:0 auto;background:#161f2a;border-radius:12px;"
"padding:24px;box-shadow:0 4px 24px rgba(0,0,0,.4)}"
"h1{font-size:20px;margin:0 0 4px}"
".sub{font-size:13px;color:#8b98a5;margin:0 0 20px}"
"label{display:block;font-size:13px;margin:14px 0 6px;color:#b9c4cf}"
"input,select{width:100%;padding:11px;border-radius:8px;border:1px solid #2c3947;"
"background:#0f1720;color:#e6edf3;font-size:15px}"
"button{width:100%;margin-top:20px;padding:12px;border:0;border-radius:8px;"
"background:#2f81f7;color:#fff;font-size:15px;font-weight:600;cursor:pointer}"
"button:active{background:#1f6feb}"
"#msg{margin-top:14px;padding:11px;border-radius:8px;font-size:14px;display:none}"
".ok{background:#12341f;color:#7ee787;display:block!important}"
".err{background:#3c1618;color:#ff7b72;display:block!important}"
".scan{margin-top:6px;font-size:13px;color:#2f81f7;cursor:pointer;"
"background:none;border:0;padding:0;width:auto}"
"</style></head><body><div class=\"card\">"
"<h1>Configurar Wi-Fi</h1>"
"<p class=\"sub\">Monitor de inversor solar</p>"
"<label for=\"ssid\">Rede</label>"
"<select id=\"ssid\"><option value=\"\">Buscando redes...</option></select>"
"<button class=\"scan\" onclick=\"scan()\">Atualizar lista</button>"
"<label for=\"pass\">Senha</label>"
"<input type=\"password\" id=\"pass\" placeholder=\"deixe vazio se aberta\">"
"<button onclick=\"salvar()\">Salvar e conectar</button>"
"<div id=\"msg\"></div></div><script>"
"function show(t,c){var m=document.getElementById('msg');"
"m.textContent=t;m.className=c;}"
"function scan(){"
"var s=document.getElementById('ssid');"
"s.innerHTML='<option value=\"\">Buscando...</option>';"
"fetch('/scan').then(r=>r.json()).then(d=>{"
"s.innerHTML='';"
"if(!d.length){s.innerHTML='<option value=\"\">Nenhuma rede</option>';return;}"
"d.forEach(n=>{var o=document.createElement('option');"
"o.value=n.ssid;o.textContent=n.ssid+' ('+n.rssi+' dBm)';s.appendChild(o);});"
"}).catch(()=>{s.innerHTML='<option value=\"\">Erro ao buscar</option>';});}"
"function salvar(){"
"var ssid=document.getElementById('ssid').value;"
"var pass=document.getElementById('pass').value;"
"if(!ssid){show('Selecione uma rede','err');return;}"
"show('Salvando...','ok');"
"fetch('/save',{method:'POST',headers:{'Content-Type':'application/json'},"
"body:JSON.stringify({ssid:ssid,pass:pass})})"
".then(r=>{if(r.ok){show('Salvo. O dispositivo vai reiniciar e conectar.','ok');}"
"else{show('Erro ao salvar','err');}})"
".catch(()=>show('Erro de comunicacao','err'));}"
"scan();"
"</script></body></html>";

static esp_err_t root_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, PAGE_HTML, HTTPD_RESP_USE_STRLEN);
}

// ------------------------------------------------------------------
// GET /scan - lista as redes visiveis
// ------------------------------------------------------------------
static esp_err_t scan_handler(httpd_req_t *req)
{
    wifi_scan_config_t cfg = { .show_hidden = false };

    esp_err_t err = esp_wifi_scan_start(&cfg, true);
    if (err != ESP_OK) {
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "[]");
    }

    uint16_t n = 0;
    esp_wifi_scan_get_ap_num(&n);
    if (n > 20) n = 20;

    wifi_ap_record_t *aps = calloc(n, sizeof(wifi_ap_record_t));
    if (!aps) {
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "[]");
    }
    esp_wifi_scan_get_ap_records(&n, aps);

    char *json = malloc(1536);
    if (!json) {
        free(aps);
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "[]");
    }

    int len = snprintf(json, 1536, "[");
    for (int i = 0; i < n && len < 1400; i++) {
        if (aps[i].ssid[0] == '\0') continue;
        len += snprintf(json + len, 1536 - len,
                        "%s{\"ssid\":\"%s\",\"rssi\":%d}",
                        (len > 1) ? "," : "", aps[i].ssid, aps[i].rssi);
    }
    snprintf(json + len, 1536 - len, "]");

    httpd_resp_set_type(req, "application/json");
    esp_err_t ret = httpd_resp_sendstr(req, json);

    free(json);
    free(aps);
    return ret;
}

// ------------------------------------------------------------------
// POST /save - grava credenciais e reinicia
// ------------------------------------------------------------------
static void restart_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(1500));
    esp_restart();
}

static bool json_get_str(const char *body, const char *key,
                         char *out, size_t out_len)
{
    char pattern[32];
    snprintf(pattern, sizeof(pattern), "\"%s\"", key);

    const char *p = strstr(body, pattern);
    if (!p) return false;

    p = strchr(p + strlen(pattern), ':');
    if (!p) return false;

    p = strchr(p, '"');
    if (!p) return false;
    p++;

    size_t i = 0;
    while (*p && *p != '"' && i < out_len - 1) {
        if (*p == '\\' && *(p + 1)) p++;    // escape simples
        out[i++] = *p++;
    }
    out[i] = '\0';
    return true;
}

static esp_err_t save_handler(httpd_req_t *req)
{
    char body[256] = {0};
    int len = req->content_len;
    if (len >= (int)sizeof(body)) len = sizeof(body) - 1;

    int received = httpd_req_recv(req, body, len);
    if (received <= 0) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    body[received] = '\0';

    char ssid[PROV_SSID_MAX] = {0};
    char pass[PROV_PASS_MAX] = {0};

    if (!json_get_str(body, "ssid", ssid, sizeof(ssid)) || ssid[0] == '\0') {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "ssid ausente");
        return ESP_FAIL;
    }
    json_get_str(body, "pass", pass, sizeof(pass));

    if (prov_save_creds(ssid, pass) != ESP_OK) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }

    httpd_resp_sendstr(req, "{\"ok\":true}");

    ESP_LOGI(TAG, "credenciais recebidas, reiniciando");
    xTaskCreate(restart_task, "restart", 2048, NULL, 5, NULL);
    return ESP_OK;
}

// ------------------------------------------------------------------
// SoftAP
// ------------------------------------------------------------------
esp_err_t prov_start_ap(void)
{
    if (ap_running) return ESP_OK;

    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);

    char ssid[32];
    snprintf(ssid, sizeof(ssid), CFG_AP_PREFIX "%02X%02X%02X",
             mac[3], mac[4], mac[5]);

    ap_netif = esp_netif_create_default_wifi_ap();

    wifi_config_t wc = { 0 };
    strlcpy((char *)wc.ap.ssid, ssid, sizeof(wc.ap.ssid));
    wc.ap.ssid_len       = strlen(ssid);
    wc.ap.channel        = CFG_AP_CHANNEL;
    wc.ap.max_connection = CFG_AP_MAX_CONN;
    wc.ap.authmode       = WIFI_AUTH_OPEN;

    // APSTA permite escanear redes enquanto o AP esta no ar
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &wc));

    httpd_config_t hcfg = HTTPD_DEFAULT_CONFIG();
    hcfg.stack_size     = 8192;
    hcfg.max_uri_handlers = 8;

    if (httpd_start(&server, &hcfg) != ESP_OK) {
        ESP_LOGE(TAG, "falha ao iniciar servidor web");
        return ESP_FAIL;
    }

    httpd_uri_t uri_root = { .uri = "/",     .method = HTTP_GET,
                             .handler = root_handler };
    httpd_uri_t uri_scan = { .uri = "/scan", .method = HTTP_GET,
                             .handler = scan_handler };
    httpd_uri_t uri_save = { .uri = "/save", .method = HTTP_POST,
                             .handler = save_handler };

    httpd_register_uri_handler(server, &uri_root);
    httpd_register_uri_handler(server, &uri_scan);
    httpd_register_uri_handler(server, &uri_save);

    ap_running = true;
    ESP_LOGI(TAG, "AP no ar: SSID '%s' (aberto), configure em http://192.168.4.1",
             ssid);
    return ESP_OK;
}

void prov_stop_ap(void)
{
    if (!ap_running) return;

    if (server) { httpd_stop(server); server = NULL; }
    esp_wifi_set_mode(WIFI_MODE_STA);
    if (ap_netif) { esp_netif_destroy_default_wifi(ap_netif); ap_netif = NULL; }

    ap_running = false;
    ESP_LOGI(TAG, "AP desligado");
}

bool prov_ap_is_running(void) { return ap_running; }

// ------------------------------------------------------------------
// Botao de reset de credenciais
// ------------------------------------------------------------------
static void button_task(void *arg)
{
    int held_ms = 0;
    bool led_state = false;

    while (1) {
        if (gpio_get_level(CFG_BUTTON_GPIO) == 0) {     // pressionado
            held_ms += 100;

            // Pisca o LED cada vez mais rapido conforme a contagem avanca
            int period = 500 - (held_ms * 400 / CFG_BUTTON_HOLD_MS);
            if (period < 80) period = 80;
            if ((held_ms % period) < 100) {
                led_state = !led_state;
                gpio_set_level(CFG_LED_GPIO, led_state);
            }

            if (held_ms >= CFG_BUTTON_HOLD_MS) {
                ESP_LOGW(TAG, "botao segurado, apagando credenciais");
                gpio_set_level(CFG_LED_GPIO, 1);
                prov_erase_creds();
                vTaskDelay(pdMS_TO_TICKS(500));
                esp_restart();
            }
        } else if (held_ms > 0) {
            held_ms = 0;
            gpio_set_level(CFG_LED_GPIO, 0);
        }

        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

esp_err_t prov_button_init(void)
{
    gpio_config_t btn = {
        .pin_bit_mask = 1ULL << CFG_BUTTON_GPIO,
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&btn));

    gpio_config_t led = {
        .pin_bit_mask = 1ULL << CFG_LED_GPIO,
        .mode         = GPIO_MODE_OUTPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&led));
    gpio_set_level(CFG_LED_GPIO, 0);

    xTaskCreate(button_task, "button", 3072, NULL, 3, NULL);
    return ESP_OK;
}