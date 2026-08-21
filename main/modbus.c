#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/uart.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "modbus.h"

static const char *TAG = "modbus";

// --- Hardware do dongle Hypontech (PIEX-0009-09) ---
// GPIO17 = TX (DI do TP8485E; a direcao DE/RE e derivada por transistor)
// GPIO16 = RX (RO do TP8485E)
// GPIO2  = mesmo no eletrico do TX; precisa ficar em alta impedancia
#define RS485_TX        GPIO_NUM_17
#define RS485_RX        GPIO_NUM_16
#define RS485_IDLE_PIN  GPIO_NUM_2

#define MB_UART         UART_NUM_1
#define MB_BAUD         9600
#define MB_BUF_SIZE     256

// 3,5 caracteres em 9600 8N1 = ~3,65 ms. Arredondado para 4 ms.
#define MB_SILENCE_MS   4
#define MB_TIMEOUT_MS   300
#define MB_RETRIES      5

#define FC_READ_HOLDING 0x03

static SemaphoreHandle_t mb_mutex;
static uint8_t  slave_addr = MB_ADDR_UNKNOWN;
static mb_stats_t stats;

// ------------------------------------------------------------------
// CRC-16 Modbus
// ------------------------------------------------------------------
static uint16_t crc16(const uint8_t *buf, int len)
{
    uint16_t crc = 0xFFFF;
    for (int i = 0; i < len; i++) {
        crc ^= buf[i];
        for (int j = 0; j < 8; j++) {
            if (crc & 1) crc = (crc >> 1) ^ 0xA001;
            else         crc >>= 1;
        }
    }
    return crc;
}

// ------------------------------------------------------------------
// Init
// ------------------------------------------------------------------
esp_err_t mb_init(void)
{
    // GPIO2 compartilha o no eletrico do TX: deixar solto para nao grampear
    gpio_reset_pin(RS485_IDLE_PIN);
    gpio_set_direction(RS485_IDLE_PIN, GPIO_MODE_INPUT);
    gpio_set_pull_mode(RS485_IDLE_PIN, GPIO_FLOATING);
    gpio_pullup_dis(RS485_IDLE_PIN);
    gpio_pulldown_dis(RS485_IDLE_PIN);

    uart_config_t cfg = {
        .baud_rate  = MB_BAUD,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_APB,
    };

    esp_err_t err;
    if ((err = uart_param_config(MB_UART, &cfg)) != ESP_OK) return err;
    if ((err = uart_driver_install(MB_UART, MB_BUF_SIZE, MB_BUF_SIZE,
                                   0, NULL, 0)) != ESP_OK) return err;
    if ((err = uart_set_pin(MB_UART, RS485_TX, RS485_RX,
                            UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE)) != ESP_OK) return err;

    mb_mutex = xSemaphoreCreateMutex();
    if (!mb_mutex) return ESP_ERR_NO_MEM;

    memset(&stats, 0, sizeof(stats));
    ESP_LOGI(TAG, "UART%d pronta: TX=%d RX=%d @ %d 8N1",
             MB_UART, RS485_TX, RS485_RX, MB_BAUD);
    return ESP_OK;
}

// ------------------------------------------------------------------
// Endereco do escravo
// ------------------------------------------------------------------
uint8_t mb_get_slave_addr(void)          { return slave_addr; }
void    mb_set_slave_addr(uint8_t addr)  { slave_addr = addr; }
void    mb_reset_slave_addr(void)        { slave_addr = MB_ADDR_UNKNOWN;
                                           stats.consecutive_failures = 0; }

// ------------------------------------------------------------------
// Transacao crua: monta o frame, envia, recebe, valida
// Nao usa mb_get_slave_addr para permitir o scan.
// ------------------------------------------------------------------
static esp_err_t mb_transact(uint8_t addr, uint16_t reg, uint16_t count,
                             uint16_t *regs_out)
{
    if (count == 0 || count > MB_MAX_REGS) return ESP_ERR_INVALID_ARG;

    uint8_t req[8] = {
        addr,
        FC_READ_HOLDING,
        (reg >> 8) & 0xFF, reg & 0xFF,
        (count >> 8) & 0xFF, count & 0xFF,
    };
    uint16_t crc = crc16(req, 6);
    req[6] = crc & 0xFF;          // CRC vai low byte primeiro
    req[7] = (crc >> 8) & 0xFF;

    uart_flush_input(MB_UART);

    // Silencio de 3,5 caracteres antes do frame
    vTaskDelay(pdMS_TO_TICKS(MB_SILENCE_MS));

    uart_write_bytes(MB_UART, req, sizeof(req));
    uart_wait_tx_done(MB_UART, pdMS_TO_TICKS(200));

    stats.requests++;

    uint8_t resp[MB_BUF_SIZE];
    int expected = 5 + count * 2;   // addr + fc + bytecount + dados + crc

    int n = uart_read_bytes(MB_UART, resp, expected,
                            pdMS_TO_TICKS(MB_TIMEOUT_MS));
    if (n <= 0) {
        stats.timeouts++;
        return ESP_ERR_TIMEOUT;
    }

    // Excecao Modbus: bit 7 do function code ligado
    if (n >= 3 && (resp[1] & 0x80)) {
        stats.exceptions++;
        ESP_LOGW(TAG, "excecao 0x%02X no reg %u", resp[2], reg);
        return ESP_FAIL;
    }

    if (n < expected) {
        stats.timeouts++;
        ESP_LOGW(TAG, "resposta curta: %d de %d", n, expected);
        return ESP_ERR_TIMEOUT;
    }

    if (resp[0] != addr || resp[1] != FC_READ_HOLDING) {
        ESP_LOGW(TAG, "cabecalho inesperado: %02X %02X", resp[0], resp[1]);
        return ESP_ERR_INVALID_RESPONSE;
    }

    if (resp[2] != count * 2) {
        ESP_LOGW(TAG, "byte count %u, esperado %u", resp[2], count * 2);
        return ESP_ERR_INVALID_RESPONSE;
    }

    uint16_t crc_calc = crc16(resp, n - 2);
    uint16_t crc_recv = (resp[n - 1] << 8) | resp[n - 2];
    if (crc_calc != crc_recv) {
        stats.crc_errors++;
        return ESP_ERR_INVALID_CRC;
    }

    for (int i = 0; i < count; i++) {
        regs_out[i] = (resp[3 + i * 2] << 8) | resp[4 + i * 2];
    }
    return ESP_OK;
}

// ------------------------------------------------------------------
// Leitura publica, com retry e serializacao
// ------------------------------------------------------------------
esp_err_t mb_read_holding(uint16_t reg, uint16_t count, uint16_t *regs_out)
{
    if (slave_addr == MB_ADDR_UNKNOWN) return ESP_ERR_INVALID_STATE;

    xSemaphoreTake(mb_mutex, portMAX_DELAY);

    esp_err_t err = ESP_FAIL;
    for (int try = 0; try < MB_RETRIES; try++) {
        err = mb_transact(slave_addr, reg, count, regs_out);
        if (err == ESP_OK) break;
        vTaskDelay(pdMS_TO_TICKS(50));
    }

    if (err == ESP_OK) stats.consecutive_failures = 0;
    else               stats.consecutive_failures++;

    xSemaphoreGive(mb_mutex);
    return err;
}

// ------------------------------------------------------------------
// Scan de endereco: varre 1..16 lendo um registrador conhecido
// ------------------------------------------------------------------
uint8_t mb_scan_slave(uint16_t probe_reg)
{
    uint16_t tmp;
    ESP_LOGI(TAG, "varrendo enderecos %d..%d", MB_ADDR_MIN, MB_ADDR_MAX);

    xSemaphoreTake(mb_mutex, portMAX_DELAY);

    uint8_t found = MB_ADDR_UNKNOWN;
    for (uint8_t a = MB_ADDR_MIN; a <= MB_ADDR_MAX; a++) {
        if (mb_transact(a, probe_reg, 1, &tmp) == ESP_OK) {
            ESP_LOGI(TAG, "escravo encontrado no endereco %d (reg %u = %u)",
                     a, probe_reg, tmp);
            found = a;
            break;
        }
    }

    xSemaphoreGive(mb_mutex);

    if (found == MB_ADDR_UNKNOWN) ESP_LOGW(TAG, "nenhum escravo respondeu");
    else                          slave_addr = found;
    return found;
}

// ------------------------------------------------------------------
// Decodificacao
// ------------------------------------------------------------------
uint16_t mb_dec_u16(const uint16_t *w) { return w[0]; }
int16_t  mb_dec_s16(const uint16_t *w) { return (int16_t)w[0]; }

uint32_t mb_dec_u32(const uint16_t *w, mb_word_order_t order)
{
    if (order == MB_WORD_HIGH_FIRST)
        return ((uint32_t)w[0] << 16) | w[1];
    else
        return ((uint32_t)w[1] << 16) | w[0];
}

int32_t mb_dec_s32(const uint16_t *w, mb_word_order_t order)
{
    return (int32_t)mb_dec_u32(w, order);
}

float mb_dec_f32(const uint16_t *w, mb_word_order_t order)
{
    union { uint32_t u; float f; } conv;
    conv.u = mb_dec_u32(w, order);
    return conv.f;
}

void mb_dec_ascii(const uint16_t *w, int nregs, char *out, size_t out_len)
{
    size_t j = 0;
    for (int i = 0; i < nregs && j + 2 < out_len; i++) {
        out[j++] = (w[i] >> 8) & 0xFF;
        out[j++] = w[i] & 0xFF;
    }
    out[j] = '\0';

    // Remove espacos e lixo no final
    while (j > 0 && (out[j - 1] == ' ' || out[j - 1] < 0x20)) {
        out[--j] = '\0';
    }
}

const mb_stats_t *mb_get_stats(void) { return &stats; }