#pragma once

#include "esp_err.h"
#include "inverter.h"

esp_err_t publisher_init(void);

// Monta o JSON a partir do snapshot e faz o POST.
// Bloqueia ate a resposta ou o timeout.
esp_err_t publisher_send(const inverter_data_t *d);

// Expoe o JSON montado, util para debug sem rede.
int publisher_build_json(const inverter_data_t *d, char *out, size_t out_len);