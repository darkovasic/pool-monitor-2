/**
 * @file sim800l_modem.h
 * @brief SIM800L modem module API
 *
 * Uses esp_modem with UART2 (pins from Kconfig). Provides init and DCE handle
 * for AT commands and PPP data mode.
 *
 * Init retries AT sync until modem responds (configurable timeout). start_ppp()
 * waits for GPRS registration (AT+CGREG) before switching to data mode.
 */

#ifndef SIM800L_MODEM_H
#define SIM800L_MODEM_H

#include "esp_err.h"
#include "esp_modem_api.h"
#include "esp_netif.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize the SIM800L modem (DTE + DCE).
 *
 * Creates UART DTE on UART_NUM_2 with pins from Kconfig, PPP netif, and
 * SIM800 DCE. Call esp_netif_init() and esp_event_loop_create_default() before
 * this if your app has not done so (e.g. from app_main).
 *
 * @return ESP_OK on success
 */
esp_err_t sim800l_modem_init(void);

/**
 * @brief Get the DCE handle for AT commands and PPP.
 *
 * Valid after sim800l_modem_init() returns ESP_OK. Use with esp_modem_* API
 * (e.g. esp_modem_set_mode(dce, ESP_MODEM_MODE_DATA) for PPP).
 *
 * @return DCE pointer, or NULL if not initialized
 */
esp_modem_dce_t *sim800l_modem_get_dce(void);

/**
 * @brief Get the PPP netif handle for IP events and PPP configuration.
 *
 * Valid after sim800l_modem_init() returns ESP_OK. Use to register for
 * IP_EVENT_PPP_GOT_IP / IP_EVENT_PPP_LOST_IP or to configure PPP params.
 *
 * @return PPP netif pointer, or NULL if not initialized
 */
esp_netif_t *sim800l_modem_get_netif(void);

/**
 * @brief Start PPP (put modem in data mode and dial).
 *
 * First polls AT+CGREG until GPRS is registered (home or roaming), then
 * switches to data mode. Register for IP_EVENT_PPP_GOT_IP before calling.
 *
 * @return ESP_OK on success, ESP_ERR_TIMEOUT if GPRS registration times out
 */
esp_err_t sim800l_modem_start_ppp(void);

/**
 * @brief Stop PPP (put modem back in command mode).
 *
 * @return ESP_OK on success
 */
esp_err_t sim800l_modem_stop_ppp(void);

#ifdef __cplusplus
}
#endif

#endif /* SIM800L_MODEM_H */
