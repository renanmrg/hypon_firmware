#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "inverter.h"

static const char *TAG = "inverter";

static inverter_data_t   data;
static SemaphoreHandle_t data_mutex;

// ------------------------------------------------------------------
// Enderecos (documento Hypontech Modbus Protocol V2.1)
// ------------------------------------------------------------------
#define REG_MANUFACTURER    30010   // ASCII, 8 regs
#define REG_MODEL           30018   // ASCII, 8 regs
#define REG_SERIAL          30026   // ASCII, 8 regs
#define REG_SAFETY          30045   // U16

#define REG_POWER_BLOCK     30100   // 6 regs: P, S, Q (S32 cada)
#define REG_STATE_BLOCK     30115   // 8 regs: estado..PV2
#define REG_GRID_BLOCK      30131   // 2 regs: tensao, corrente
#define REG_FREQ            30140   // U16, 0,01 Hz
#define REG_ENERGY_TOTAL    30154   // Float32, kWh

esp_err_t inverter_init(void)
{
    memset(&data, 0, sizeof(data));
    data_mutex = xSemaphoreCreateMutex();
    if (!data_mutex) return ESP_ERR_NO_MEM;
    return ESP_OK;
}

const char *inverter_state_str(uint16_t state)
{
    switch (state) {
        case INV_STATE_WAIT:   return "wait";
        case INV_STATE_NORMAL: return "normal";
        case INV_STATE_FAULT:  return "fault";
        default:               return "unknown";
    }
}

// ------------------------------------------------------------------
// Identificacao: le uma vez e guarda
// ------------------------------------------------------------------
esp_err_t inverter_read_identity(void)
{
    if (data.identified) return ESP_OK;

    uint16_t w[8];
    char texto[24];
    esp_err_t err;

    xSemaphoreTake(data_mutex, portMAX_DELAY);

    if ((err = mb_read_holding(REG_MANUFACTURER, 8, w)) != ESP_OK) goto out;
    mb_dec_ascii(w, 8, texto, sizeof(texto));
    strlcpy(data.manufacturer, texto, sizeof(data.manufacturer));

    if ((err = mb_read_holding(REG_MODEL, 8, w)) != ESP_OK) goto out;
    mb_dec_ascii(w, 8, texto, sizeof(texto));
    strlcpy(data.model, texto, sizeof(data.model));

    if ((err = mb_read_holding(REG_SERIAL, 8, w)) != ESP_OK) goto out;
    mb_dec_ascii(w, 8, texto, sizeof(texto));
    strlcpy(data.serial, texto, sizeof(data.serial));

    if ((err = mb_read_holding(REG_SAFETY, 1, w)) != ESP_OK) goto out;
    data.safety_type = mb_dec_u16(w);

    data.modbus_addr = mb_get_slave_addr();
    data.identified  = true;

    ESP_LOGI(TAG, "identificado: %s %s serial=%s safety=%u addr=%u",
             data.manufacturer, data.model, data.serial,
             data.safety_type, data.modbus_addr);

out:
    xSemaphoreGive(data_mutex);
    if (err != ESP_OK) ESP_LOGW(TAG, "falha ao ler identificacao");
    return err;
}

// ------------------------------------------------------------------
// Ciclo de leitura
// ------------------------------------------------------------------
esp_err_t inverter_poll(void)
{
    uint16_t w[8];
    esp_err_t err;
    inverter_data_t tmp;

    // Trabalha numa copia e so publica se tudo der certo
    xSemaphoreTake(data_mutex, portMAX_DELAY);
    memcpy(&tmp, &data, sizeof(tmp));
    xSemaphoreGive(data_mutex);

    // --- Potencias: 30100..30105 (3x S32) ---
    if ((err = mb_read_holding(REG_POWER_BLOCK, 6, w)) != ESP_OK) goto fail;
    tmp.power_active_w     = mb_dec_s32(&w[0], INV_WORD_ORDER);
    tmp.power_apparent_va  = mb_dec_s32(&w[2], INV_WORD_ORDER);
    tmp.power_reactive_var = mb_dec_s32(&w[4], INV_WORD_ORDER);

    // --- Estado e PV: 30115..30122 ---
    if ((err = mb_read_holding(REG_STATE_BLOCK, 8, w)) != ESP_OK) goto fail;
    tmp.state         = w[0];
    // w[1] = 30116, reservado
    tmp.fault_code    = w[2];
    tmp.warning_code  = w[3];
    tmp.pv1_voltage_v = w[4] / 10.0f;
    tmp.pv1_current_a = w[5] / 10.0f;
    tmp.pv2_voltage_v = w[6] / 10.0f;
    tmp.pv2_current_a = w[7] / 10.0f;

    // --- Rede: 30131..30132 ---
    if ((err = mb_read_holding(REG_GRID_BLOCK, 2, w)) != ESP_OK) goto fail;
    tmp.grid_voltage_v = w[0] / 10.0f;
    tmp.grid_current_a = w[1] / 10.0f;

    // --- Frequencia: 30140 ---
    if ((err = mb_read_holding(REG_FREQ, 1, w)) != ESP_OK) goto fail;
    tmp.grid_frequency_hz = w[0] / 100.0f;

    // --- Energia total: 30154 (Float32) ---
    if ((err = mb_read_holding(REG_ENERGY_TOTAL, 2, w)) != ESP_OK) goto fail;
    tmp.energy_total_kwh = mb_dec_f32(w, INV_WORD_ORDER);

    time(&tmp.ts);
    tmp.valid = true;
    tmp.read_ok++;

    xSemaphoreTake(data_mutex, portMAX_DELAY);
    memcpy(&data, &tmp, sizeof(data));
    xSemaphoreGive(data_mutex);

    ESP_LOGI(TAG, "%s P=%ldW PV1=%.1fV/%.1fA rede=%.1fV %.2fHz E=%.1fkWh",
             inverter_state_str(tmp.state), (long)tmp.power_active_w,
             tmp.pv1_voltage_v, tmp.pv1_current_a,
             tmp.grid_voltage_v, tmp.grid_frequency_hz,
             tmp.energy_total_kwh);
    return ESP_OK;

fail:
    xSemaphoreTake(data_mutex, portMAX_DELAY);
    data.valid = false;
    data.read_fail++;
    xSemaphoreGive(data_mutex);
    ESP_LOGW(TAG, "ciclo de leitura falhou (%s)", esp_err_to_name(err));
    return err;
}

void inverter_snapshot(inverter_data_t *out)
{
    xSemaphoreTake(data_mutex, portMAX_DELAY);
    memcpy(out, &data, sizeof(*out));
    xSemaphoreGive(data_mutex);
}