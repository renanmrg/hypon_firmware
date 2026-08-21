#pragma once

// ------------------------------------------------------------------
// Endpoint do backend
// Fixo no binario: os dados sempre passam pela API propria.
// As credenciais Wi-Fi ficam na NVS, configuradas via SoftAP.
// ------------------------------------------------------------------
#define CFG_API_URL         "http://seu-backend.exemplo/api/v1/inverter/readings"
#define CFG_API_KEY         "sua-chave-aqui"

#define CFG_FW_VERSION      "0.1.0"

// ------------------------------------------------------------------
// Temporizacao
// ------------------------------------------------------------------
#define CFG_POLL_PERIOD_MS      10000   // leitura Modbus
#define CFG_PUBLISH_PERIOD_MS   60000   // POST para o backend

#define CFG_HTTP_TIMEOUT_MS     10000

// Backoff de reconexao Wi-Fi
#define CFG_WIFI_RETRY_MIN_MS   1000
#define CFG_WIFI_RETRY_MAX_MS   60000

// ------------------------------------------------------------------
// Provisioning
// ------------------------------------------------------------------
#define CFG_AP_PREFIX           "RTM-"
#define CFG_AP_CHANNEL          1
#define CFG_AP_MAX_CONN         4

// GPIOs do dongle
#define CFG_LED_GPIO            32
#define CFG_BUTTON_GPIO         33      // pad DEBUG, pull-up, ativo baixo

// Segurar o botao por este tempo apaga as credenciais
#define CFG_BUTTON_HOLD_MS      10000

// Falhas de autenticacao consecutivas antes de assumir senha errada
// e limpar as credenciais. Motivos considerados: 2, 15, 204.
#define CFG_AUTH_FAIL_LIMIT     15

// Registrador usado para descobrir o endereco do escravo
#define CFG_PROBE_REG           30045

// Falhas consecutivas antes de re-escanear o endereco Modbus
#define CFG_RESCAN_THRESHOLD    20

// ------------------------------------------------------------------
// OTA
// ------------------------------------------------------------------
#define CFG_OTA_MANIFEST_URL    "https://seu-backend.exemplo/fw/manifest.json"

#define CFG_OTA_CHECK_PERIOD_MS (6 * 60 * 60 * 1000)   // 6 horas
#define CFG_OTA_CHECK_DELAY_MS  (2 * 60 * 1000)        // espera no boot

// Ciclos de leitura OK antes de marcar a imagem como valida
#define CFG_OTA_HEALTH_CYCLES   3