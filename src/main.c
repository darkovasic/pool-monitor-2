#include "esp_netif.h"
#include "esp_event.h"
#include "esp_log.h"
#include "sim800l_modem.h"

static const char *TAG = "main";

void app_main(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    esp_err_t err = sim800l_modem_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "sim800l_modem_init failed: %s", esp_err_to_name(err));
        return;
    }
    ESP_LOGI(TAG, "SIM800L modem initialized, DCE ready for AT/PPP");
}