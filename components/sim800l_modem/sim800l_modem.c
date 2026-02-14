/**
 * @file sim800l_modem.c
 * @brief SIM800L modem component using esp_modem
 *
 * Provides init, PPP start/stop, and network readiness handling:
 * - Waits for modem AT response on boot (retry loop; modem may be slow to power up)
 * - Waits for GPRS registration (AT+CGREG) before starting PPP (AT ready != network ready)
 * - Uses esp_modem for UART DTE, SIM800 DCE, and PPP netif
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

/**
 * Initialize SIM800L modem: create UART DTE, DCE, PPP netif, and verify modem responds.
 * Retries AT sync until modem replies or timeout; modem can take several seconds to boot.
 */
esp_err_t sim800l_modem_init(void)
{
    if (s_dce != NULL) {
        ESP_LOGW(TAG, "already initialized");
        return ESP_OK;
    }

    /* Configure UART2 for modem (TX/RX pins and baud from Kconfig) */
    esp_modem_dte_config_t dte_config = ESP_MODEM_DTE_DEFAULT_CONFIG();
    dte_config.uart_config.port_num = UART_NUM_2;
    dte_config.uart_config.tx_io_num = CONFIG_SIM800L_MODEM_UART_TX_PIN;
    dte_config.uart_config.rx_io_num = CONFIG_SIM800L_MODEM_UART_RX_PIN;
    dte_config.uart_config.baud_rate = CONFIG_SIM800L_MODEM_UART_BAUD;
    dte_config.uart_config.rts_io_num = UART_PIN_NO_CHANGE;
    dte_config.uart_config.cts_io_num = UART_PIN_NO_CHANGE;
    dte_config.uart_config.flow_control = ESP_MODEM_FLOW_CONTROL_NONE;

    /* DCE config: APN for GPRS/PPP from Kconfig */
    esp_modem_dce_config_t dce_config = ESP_MODEM_DCE_DEFAULT_CONFIG(CONFIG_SIM800L_MODEM_PPP_APN);

    /* Create PPP network interface; esp_modem will attach it when switching to data mode */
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

    /* Modem may need several seconds to boot. Retry AT sync until it responds or timeout. */
    ESP_LOGI(TAG, "waiting for modem (up to %lu s, retry every %lu ms)...",
             (unsigned long)CONFIG_SIM800L_MODEM_INIT_RETRY_SEC,
             (unsigned long)interval_ms);

    while (elapsed < retry_ms) {
        err = esp_modem_sync(s_dce);  /* Sends AT and waits for OK */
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

/** Return DCE handle for direct AT commands (e.g. via esp_modem API). */
esp_modem_dce_t *sim800l_modem_get_dce(void)
{
    return s_dce;
}

/** Return PPP netif handle for IP events and PPP configuration. */
esp_netif_t *sim800l_modem_get_netif(void)
{
    return s_netif;
}

/* AT+CGREG response <stat> values: 1=home network, 5=roaming. 0,2,3,4 = not registered. */
#define CGREG_REGISTERED_HOME   1
#define CGREG_REGISTERED_ROAM   5

/**
 * Query GPRS registration state via AT+CGREG? (SIM800L uses CGREG for packet data).
 * esp_modem's get_network_registration_state uses CEREG (LTE-only), so we use raw AT.
 */
static esp_err_t get_gprs_registration_state(int *out_state)
{
    char out[128];
    esp_err_t err = esp_modem_at(s_dce, "AT+CGREG?", out, 3000);
    if (err != ESP_OK) {
        return err;
    }
    /* Parse response "+CGREG: <n>,<stat>": n=URC mode, stat=registration state */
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

/**
 * Poll AT+CGREG until modem reports GPRS registered (home or roaming) or timeout.
 * AT ready does not mean network registered; PPP will fail if we start too early.
 */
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

/**
 * Start PPP: wait for GPRS registration, then switch modem to data mode.
 * Register for IP_EVENT_PPP_GOT_IP before calling to know when connected.
 */
esp_err_t sim800l_modem_start_ppp(void)
{
    if (s_dce == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    /* Must be registered on GPRS network before starting PPP */
    esp_err_t err = wait_for_network_registration();
    if (err != ESP_OK) {
        return err;
    }
    /* Switch to PPP data mode; modem will GPRS attach and dial */
    return esp_modem_set_mode(s_dce, ESP_MODEM_MODE_DATA);
}

/** Stop PPP and return modem to command mode. */
esp_err_t sim800l_modem_stop_ppp(void)
{
    if (s_dce == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    return esp_modem_set_mode(s_dce, ESP_MODEM_MODE_COMMAND);
}
