#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

// Inicializa NVS, netif, e comeca a conectar.
// Retorna assim que a conexao e disparada; nao bloqueia esperando IP.
esp_err_t wifi_init(void);

// True se tem IP valido no momento.
bool wifi_is_connected(void);

// Bloqueia ate ter IP ou estourar o timeout. 0 = espera indefinida.
bool wifi_wait_connected(uint32_t timeout_ms);

// RSSI da conexao atual, ou 0 se desconectado.
int8_t wifi_get_rssi(void);

// MAC da interface STA, formatado "aa:bb:cc:dd:ee:ff".
const char *wifi_get_mac_str(void);