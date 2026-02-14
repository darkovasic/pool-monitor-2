#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "esp_log.h"
#include "sim800l_modem.h"

static const char *TAG = "main";

#define PPP_CONNECTED_BIT  BIT0
#define PPP_LOST_IP_BIT    BIT1

static EventGroupHandle_t s_event_group;

static void on_ip_event(void *arg, esp_event_base_t event_base,
                        int32_t event_id, void *event_data)
{
    if (event_id == IP_EVENT_PPP_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        ESP_LOGI(TAG, "PPP connected: IP " IPSTR ", gw " IPSTR,
                 IP2STR(&event->ip_info.ip), IP2STR(&event->ip_info.gw));
        xEventGroupSetBits(s_event_group, PPP_CONNECTED_BIT);
    } else if (event_id == IP_EVENT_PPP_LOST_IP) {
        ESP_LOGI(TAG, "PPP lost IP");
        xEventGroupSetBits(s_event_group, PPP_LOST_IP_BIT);
    }
}

void app_main(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    s_event_group = xEventGroupCreate();
    if (s_event_group == NULL) {
        ESP_LOGE(TAG, "failed to create event group");
        return;
    }

    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, &on_ip_event, NULL));

    esp_err_t err = sim800l_modem_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "sim800l_modem_init failed: %s", esp_err_to_name(err));
        return;
    }
    ESP_LOGI(TAG, "SIM800L modem initialized, starting PPP");

    err = sim800l_modem_start_ppp();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "sim800l_modem_start_ppp failed: %s", esp_err_to_name(err));
        return;
    }

    ESP_LOGI(TAG, "Waiting for PPP connection (60s timeout)");
    EventBits_t bits = xEventGroupWaitBits(s_event_group,
                                           PPP_CONNECTED_BIT | PPP_LOST_IP_BIT,
                                           pdFALSE, pdFALSE,
                                           pdMS_TO_TICKS(60000));

    if (bits & PPP_CONNECTED_BIT) {
        ESP_LOGI(TAG, "PPP connected, cellular data ready");
    } else {
        ESP_LOGW(TAG, "PPP connection timeout or failed");
        sim800l_modem_stop_ppp();
    }
}