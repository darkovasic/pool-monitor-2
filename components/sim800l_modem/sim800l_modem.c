/**
 * @file sim800l_modem.c
 * @brief SIM800L modem component using esp_modem
 */

#include "sim800l_modem.h"
#include "esp_modem_api.h"
#include "esp_netif.h"
#include "esp_netif_ppp.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>
#include <stdlib.h>
#include "sdkconfig.h"

static const char *TAG = "sim800l_modem";

static esp_modem_dce_t *s_dce = NULL;
static esp_netif_t *s_netif = NULL;

esp_err_t sim800l_modem_init(void)
{
    if (s_dce != NULL) {
        ESP_LOGW(TAG, "already initialized");
        return ESP_OK;
    }

    esp_modem_dte_config_t dte_config = ESP_MODEM_DTE_DEFAULT_CONFIG();
    dte_config.uart_config.port_num = UART_NUM_2;
    dte_config.uart_config.tx_io_num = CONFIG_SIM800L_MODEM_UART_TX_PIN;
    dte_config.uart_config.rx_io_num = CONFIG_SIM800L_MODEM_UART_RX_PIN;
    dte_config.uart_config.baud_rate = CONFIG_SIM800L_MODEM_UART_BAUD;
    dte_config.uart_config.rts_io_num = UART_PIN_NO_CHANGE;
    dte_config.uart_config.cts_io_num = UART_PIN_NO_CHANGE;
    dte_config.uart_config.flow_control = ESP_MODEM_FLOW_CONTROL_NONE;

    esp_modem_dce_config_t dce_config = ESP_MODEM_DCE_DEFAULT_CONFIG(CONFIG_SIM800L_MODEM_PPP_APN);

    esp_netif_config_t netif_ppp_config = ESP_NETIF_DEFAULT_PPP();
    s_netif = esp_netif_new(&netif_ppp_config);
    if (s_netif == NULL) {
        ESP_LOGE(TAG, "failed to create PPP netif");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Initializing SIM800L on UART2 (TX=%d RX=%d, %d baud)",
             CONFIG_SIM800L_MODEM_UART_TX_PIN, CONFIG_SIM800L_MODEM_UART_RX_PIN,
             CONFIG_SIM800L_MODEM_UART_BAUD);

    s_dce = esp_modem_new_dev(ESP_MODEM_DCE_SIM800, &dte_config, &dce_config, s_netif);
    if (s_dce == NULL) {
        ESP_LOGE(TAG, "failed to create modem DCE");
        esp_netif_destroy(s_netif);
        s_netif = NULL;
        return ESP_FAIL;
    }

    esp_err_t err;
    uint32_t retry_ms = CONFIG_SIM800L_MODEM_INIT_RETRY_SEC * 1000U;
    uint32_t interval_ms = CONFIG_SIM800L_MODEM_INIT_RETRY_INTERVAL_MS;
    uint32_t elapsed = 0;

    ESP_LOGI(TAG, "waiting for modem (up to %lu s, retry every %lu ms)...",
             (unsigned long)CONFIG_SIM800L_MODEM_INIT_RETRY_SEC,
             (unsigned long)interval_ms);

    while (elapsed < retry_ms) {
        err = esp_modem_sync(s_dce);
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "modem responded to AT (ready after %lu ms)", (unsigned long)elapsed);
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(interval_ms));
        elapsed += interval_ms;
    }

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "modem sync failed after %lu s: %s (no AT response - check power/wiring)",
                 (unsigned long)(elapsed / 1000), esp_err_to_name(err));
        esp_modem_destroy(s_dce);
        esp_netif_destroy(s_netif);
        s_dce = NULL;
        s_netif = NULL;
        return err;
    }
    return ESP_OK;
}

esp_modem_dce_t *sim800l_modem_get_dce(void)
{
    return s_dce;
}

esp_netif_t *sim800l_modem_get_netif(void)
{
    return s_netif;
}

/* GPRS reg states from AT+CGREG: 1=home, 5=roaming. 0,2,3,4 = not ready. */
#define CGREG_REGISTERED_HOME   1
#define CGREG_REGISTERED_ROAM   5

static esp_err_t get_gprs_registration_state(int *out_state)
{
    char out[128];
    esp_err_t err = esp_modem_at(s_dce, "AT+CGREG?", out, 3000);
    if (err != ESP_OK) {
        return err;
    }
    /* Parse "+CGREG: <n>,<stat>" - we want stat (1=home, 5=roaming) */
    const char *p = strstr(out, "+CGREG:");
    if (p == NULL) {
        return ESP_FAIL;
    }
    p = strchr(p, ',');
    if (p == NULL) {
        return ESP_FAIL;
    }
    int stat = atoi(p + 1);
    *out_state = stat;
    return ESP_OK;
}

static esp_err_t wait_for_network_registration(void)
{
    uint32_t timeout_ms = (uint32_t)CONFIG_SIM800L_MODEM_NETWORK_WAIT_SEC * 1000U;
    uint32_t interval_ms = (uint32_t)CONFIG_SIM800L_MODEM_NETWORK_POLL_INTERVAL_MS;
    uint32_t elapsed = 0;
    int state = -1;

    ESP_LOGI(TAG, "waiting for GPRS network registration (up to %d s)...",
             CONFIG_SIM800L_MODEM_NETWORK_WAIT_SEC);

    while (elapsed < timeout_ms) {
        esp_err_t err = get_gprs_registration_state(&state);
        if (err == ESP_OK && (state == CGREG_REGISTERED_HOME || state == CGREG_REGISTERED_ROAM)) {
            ESP_LOGI(TAG, "GPRS registered (state=%d %s) after %lu s", state,
                     state == CGREG_REGISTERED_ROAM ? "roaming" : "home",
                     (unsigned long)(elapsed / 1000));
            return ESP_OK;
        }
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "AT+CGREG? failed: %s", esp_err_to_name(err));
        }
        vTaskDelay(pdMS_TO_TICKS(interval_ms));
        elapsed += interval_ms;
    }

    ESP_LOGE(TAG, "GPRS registration timeout after %d s (last state=%d)",
             CONFIG_SIM800L_MODEM_NETWORK_WAIT_SEC, state);
    return ESP_ERR_TIMEOUT;
}

esp_err_t sim800l_modem_start_ppp(void)
{
    if (s_dce == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = wait_for_network_registration();
    if (err != ESP_OK) {
        return err;
    }
    return esp_modem_set_mode(s_dce, ESP_MODEM_MODE_DATA);
}

esp_err_t sim800l_modem_stop_ppp(void)
{
    if (s_dce == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    return esp_modem_set_mode(s_dce, ESP_MODEM_MODE_COMMAND);
}
