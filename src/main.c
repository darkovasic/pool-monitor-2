/**
 * @file main.c
 * @brief ESP32 + SIM800L PPP cellular data connection
 *
 * Flow: init netif/event loop -> init modem (retry AT until ready)
 * -> register IP event handler -> start PPP (waits for GPRS registration)
 * -> block until IP_EVENT_PPP_GOT_IP or timeout -> test HTTP GET
 */

#include <time.h>
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "sdkconfig.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "esp_sleep.h"
#if CONFIG_HTTP_TEST_ON_PPP_CONNECT
#include "esp_http_client.h"
#endif
#include "sim800l_modem.h"

static const char *TAG = "main";

#define PPP_CONNECTED_BIT  BIT0
#define PPP_LOST_IP_BIT    BIT1

static EventGroupHandle_t s_event_group;

#if CONFIG_HTTP_TEST_ON_PPP_CONNECT
#define HTTP_TEST_URL         "http://example.com"
#define HTTP_TEST_TIMEOUT_MS  15000

/** Perform a simple HTTP GET to verify end-to-end cellular connectivity. */
static void do_http_test(void)
{
    esp_http_client_config_t config = {
        .url = HTTP_TEST_URL,
        .timeout_ms = HTTP_TEST_TIMEOUT_MS,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client == NULL) {
        ESP_LOGE(TAG, "HTTP client init failed");
        return;
    }

    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    int content_len = esp_http_client_get_content_length(client);
    esp_http_client_cleanup(client);

    if (err == ESP_OK && status == 200) {
        ESP_LOGI(TAG, "HTTP test OK: %s -> status %d, content-length %d",
                 HTTP_TEST_URL, status, content_len);
    } else {
        ESP_LOGW(TAG, "HTTP test failed: err=%s, status=%d",
                 esp_err_to_name(err), status);
    }
}
#endif /* CONFIG_HTTP_TEST_ON_PPP_CONNECT */

/** Handle IP events: set event bits when PPP gets or loses IP. */
static void on_ip_event(void *arg, esp_event_base_t event_base,
                        int32_t event_id, void *event_data)
{
    if (event_id == IP_EVENT_PPP_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        ESP_LOGI(TAG, "PPP connected: IP " IPSTR ", gw " IPSTR,
                 IP2STR(&event->ip_info.ip), IP2STR(&event->ip_info.gw));
        xEventGroupSetBits(s_event_group, PPP_CONNECTED_BIT);  /* Unblock app_main wait */
    } else if (event_id == IP_EVENT_PPP_LOST_IP) {
        ESP_LOGI(TAG, "PPP lost IP");
        xEventGroupSetBits(s_event_group, PPP_LOST_IP_BIT);
    }
}

void app_main(void)
{
    /* Required before creating netif and registering events */
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    /* Set timezone for localtime() (SNTP returns UTC) */
    if (strlen(CONFIG_APP_TIMEZONE) > 0) {
        setenv("TZ", CONFIG_APP_TIMEZONE, 1);
        tzset();
    }

    s_event_group = xEventGroupCreate();  /* Used to wait for PPP_GOT_IP */
    if (s_event_group == NULL) {
        ESP_LOGE(TAG, "failed to create event group");
        return;
    }

    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, &on_ip_event, NULL));

    /* Init modem: UART DTE, DCE, netif; retries AT sync until modem responds */
    esp_err_t err = sim800l_modem_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "sim800l_modem_init failed: %s", esp_err_to_name(err));
        return;
    }
    ESP_LOGI(TAG, "SIM800L modem initialized");

    /* Print battery as soon as available */
    int voltage_mv, bcs, bcl;
    if (sim800l_modem_get_battery_status(&voltage_mv, &bcs, &bcl) == ESP_OK) {
        ESP_LOGI(TAG, "Battery: %d mV, charge=%d, level=%d%%", voltage_mv, bcs, bcl);
    } else {
        ESP_LOGW(TAG, "Battery status read failed");
    }

    /* Retry NITZ for up to 15s (no data usage). Separate from GPRS. */
    struct tm nitz_dt;
    bool nitz_ok = sim800l_modem_retry_nitz(&nitz_dt, CONFIG_SIM800L_MODEM_NITZ_RETRY_SEC);
    if (nitz_ok) {
        char buf[32];
        strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &nitz_dt);
        ESP_LOGI(TAG, "Modem RTC (NITZ): %s", buf);
    }

    /* Wait for GPRS (needed for PPP), then start PPP */
    err = sim800l_modem_wait_network_registration();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "sim800l_modem_wait_network_registration failed: %s", esp_err_to_name(err));
        return;
    }

    /* Start PPP (GPRS registered, switch to data mode) */
    err = sim800l_modem_start_ppp();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "sim800l_modem_start_ppp failed: %s", esp_err_to_name(err));
        return;
    }

    /* Block until PPP negotiates IP or timeout; on_ip_event sets bits when done */
    ESP_LOGI(TAG, "Waiting for PPP connection (60s timeout)");
    EventBits_t bits = xEventGroupWaitBits(s_event_group,
                                           PPP_CONNECTED_BIT | PPP_LOST_IP_BIT,
                                           pdFALSE, pdFALSE,
                                           pdMS_TO_TICKS(60000));

    if (bits & PPP_CONNECTED_BIT) {
        ESP_LOGI(TAG, "PPP connected, cellular data ready");
#if CONFIG_SNTP_SYNC_ON_PPP_CONNECT
        /* SNTP fallback only when NITZ failed (saves cellular data) */
        if (!nitz_ok) {
            esp_sntp_config_t sntp_cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
            if (esp_netif_sntp_init(&sntp_cfg) == ESP_OK) {
                int retry = 0;
                while (esp_netif_sntp_sync_wait(pdMS_TO_TICKS(2000)) != ESP_OK && ++retry < 15) {
                    ESP_LOGI(TAG, "SNTP sync wait... (%d/15)", retry);
                }
                if (retry < 15) {
                    time_t now;
                    struct tm ti;
                    time(&now);
                    localtime_r(&now, &ti);
                    char buf[32];
                    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &ti);
                    ESP_LOGI(TAG, "Network time (SNTP): %s", buf);
                } else {
                    ESP_LOGW(TAG, "SNTP sync timeout");
                }
                esp_netif_sntp_deinit();
            } else {
                ESP_LOGW(TAG, "SNTP init failed");
            }
        } else {
            ESP_LOGI(TAG, "SNTP skipped (NITZ already set, saving data)");
        }
#endif
#if CONFIG_HTTP_TEST_ON_PPP_CONNECT
        do_http_test();
#endif
    } else {
        ESP_LOGW(TAG, "PPP connection timeout or failed");
        sim800l_modem_stop_ppp();  /* Return modem to command mode */
    }

#if CONFIG_APP_DEEP_SLEEP_AFTER_MAIN_SEC > 0
    /* Power down modem and deep sleep for configured duration */
    sim800l_modem_power_down();
    ESP_LOGI(TAG, "Entering deep sleep for %d s", CONFIG_APP_DEEP_SLEEP_AFTER_MAIN_SEC);
    esp_sleep_enable_timer_wakeup((uint64_t)CONFIG_APP_DEEP_SLEEP_AFTER_MAIN_SEC * 1000000);
    esp_deep_sleep_start();
#endif
}