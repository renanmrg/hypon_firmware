#pragma once

#include <stdbool.h>
#include "esp_err.h"

#define PROV_SSID_MAX   33
#define PROV_PASS_MAX   65

typedef struct {
    char ssid[PROV_SSID_MAX];
    char pass[PROV_PASS_MAX];
} prov_creds_t;

// Le as credenciais salvas. ESP_ERR_NVS_NOT_FOUND se nunca foi configurado.
esp_err_t prov_load_creds(prov_creds_t *out);

// Salva credenciais na NVS.
esp_err_t prov_save_creds(const char *ssid, const char *pass);

// Apaga as credenciais salvas.
esp_err_t prov_erase_creds(void);

// True se ha credenciais salvas.
bool prov_has_creds(void);

// Sobe o SoftAP + servidor web de configuracao.
// O SSID sai como "RTM-XXXXXX" (ultimos 3 bytes do MAC).
esp_err_t prov_start_ap(void);

// Derruba o AP e o servidor web.
void prov_stop_ap(void);

// True se o AP de configuracao esta no ar.
bool prov_ap_is_running(void);

// Inicializa o botao de reset de credenciais (GPIO33, pull-up,
// aciona com nivel baixo). Cria a task de monitoramento.
esp_err_t prov_button_init(void);