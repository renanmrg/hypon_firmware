#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <time.h>
#include "esp_err.h"
#include "modbus.h"

// Estados do inversor (registrador 30115)
#define INV_STATE_WAIT      0
#define INV_STATE_NORMAL    1
#define INV_STATE_FAULT     2

typedef struct {
    // --- Identificacao: lida uma vez no boot ---
    char     manufacturer[20];
    char     model[20];
    char     serial[20];
    uint16_t safety_type;
    uint8_t  modbus_addr;
    bool     identified;

    // --- Leitura ciclica ---
    time_t   ts;                    // momento da leitura
    uint16_t state;                 // 0=wait 1=normal 2=fault
    uint16_t fault_code;
    uint16_t warning_code;

    int32_t  power_active_w;
    int32_t  power_apparent_va;
    int32_t  power_reactive_var;

    float    pv1_voltage_v;
    float    pv1_current_a;
    float    pv2_voltage_v;
    float    pv2_current_a;

    float    grid_voltage_v;
    float    grid_current_a;
    float    grid_frequency_hz;

    float    energy_total_kwh;

    // --- Diagnostico ---
    bool     valid;                 // ultima leitura completa foi OK
    uint32_t read_ok;
    uint32_t read_fail;
} inverter_data_t;

// Ordem das words em tipos de 32 bits.
// Contra o inversor real: se as potencias vierem absurdas, trocar
// para MB_WORD_LOW_FIRST.
#define INV_WORD_ORDER  MB_WORD_HIGH_FIRST

esp_err_t inverter_init(void);

// Le a identificacao (fabricante, modelo, serial, safety).
// Idempotente: nao faz nada se ja identificado.
esp_err_t inverter_read_identity(void);

// Executa um ciclo completo de leitura e atualiza a struct interna.
esp_err_t inverter_poll(void);

// Copia o estado atual para o chamador (thread-safe).
void inverter_snapshot(inverter_data_t *out);

// Texto do estado, para log
const char *inverter_state_str(uint16_t state);