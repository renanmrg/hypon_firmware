#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "modbus.h"
#include "inverter.h"
#include "wifi.h"
#include "publisher.h"
#include "provisioning.h"
#include "driver/gpio.h"
#include "config.h"

static const char *TAG = "app";

// ------------------------------------------------------------------
// Leitura Modbus - roda independente da rede
// ------------------------------------------------------------------
static void modbus_task(void *arg)
{
    while (mb_get_slave_addr() == MB_ADDR_UNKNOWN) {
        if (mb_scan_slave(CFG_PROBE_REG) == MB_ADDR_UNKNOWN) {
            ESP_LOGW(TAG, "inversor nao encontrado, nova tentativa em 10s");
            vTaskDelay(pdMS_TO_TICKS(10000));
        }
    }

    inverter_read_identity();

    while (1) {
        inverter_poll();

        const mb_stats_t *s = mb_get_stats();
        if (s->consecutive_failures > CFG_RESCAN_THRESHOLD) {
            ESP_LOGW(TAG, "muitas falhas seguidas, re-escaneando endereco");
            mb_reset_slave_addr();
            while (mb_get_slave_addr() == MB_ADDR_UNKNOWN) {
                if (mb_scan_slave(CFG_PROBE_REG) == MB_ADDR_UNKNOWN)
                    vTaskDelay(pdMS_TO_TICKS(10000));
            }
            inverter_read_identity();
        }

        vTaskDelay(pdMS_TO_TICKS(CFG_POLL_PERIOD_MS));
    }
}

// ------------------------------------------------------------------
// Publicacao
// ------------------------------------------------------------------
static void publish_task(void *arg)
{
    inverter_data_t d;

    wifi_wait_connected(0);

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(CFG_PUBLISH_PERIOD_MS));

        inverter_snapshot(&d);
        if (!d.valid) {
            ESP_LOGW(TAG, "sem leitura valida, pulando publicacao");
            continue;
        }
        publisher_send(&d);
    }
}

// ------------------------------------------------------------------
// LED de status
//   AP no ar        -> pisca rapido (200 ms)
//   sem rede        -> pisca devagar (1 s)
//   tudo OK         -> aceso fixo
// O botao assume o LED enquanto pressionado.
// ------------------------------------------------------------------
static void led_task(void *arg)
{
    bool on = false;

    while (1) {
        if (prov_ap_is_running()) {
            on = !on;
            gpio_set_level(CFG_LED_GPIO, on);
            vTaskDelay(pdMS_TO_TICKS(200));
        } else if (!wifi_is_connected()) {
            on = !on;
            gpio_set_level(CFG_LED_GPIO, on);
            vTaskDelay(pdMS_TO_TICKS(1000));
        } else {
            gpio_set_level(CFG_LED_GPIO, 1);
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "firmware v%s iniciando", CFG_FW_VERSION);

    // Botao e LED primeiro: permitem recuperacao mesmo se algo abaixo falhar
    ESP_ERROR_CHECK(prov_button_init());

    ESP_ERROR_CHECK(mb_init());
    ESP_ERROR_CHECK(inverter_init());
    ESP_ERROR_CHECK(wifi_init());
    ESP_ERROR_CHECK(publisher_init());

    xTaskCreate(led_task, "led", 2048, NULL, 2, NULL);

    // Em modo de configuracao nao adianta ler nem publicar
    if (!prov_ap_is_running()) {
        xTaskCreate(modbus_task,  "modbus",  4096, NULL, 5, NULL);
        xTaskCreate(publish_task, "publish", 8192, NULL, 4, NULL);
    } else {
        ESP_LOGW(TAG, "modo de configuracao: conecte no AP e configure o Wi-Fi");
    }
}