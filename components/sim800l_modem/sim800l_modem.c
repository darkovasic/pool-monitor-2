/**
 * @file sim800l_modem.c
 * @brief SIM800L modem component using esp_modem
 */

#include "sim800l_modem.h"
#include "esp_modem_api.h"
#include "esp_netif.h"
#include "esp_netif_ppp.h"
#include "esp_log.h"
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

    return ESP_OK;
}

esp_modem_dce_t *sim800l_modem_get_dce(void)
{
    return s_dce;
}
