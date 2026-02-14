/**
 * @file sim800l_modem.h
 * @brief SIM800L modem module API
 *
 * Uses esp_modem with UART2 (GPIO16 RX, GPIO17 TX). Provides init and DCE handle
 * for AT commands and PPP data mode.
 */

#ifndef SIM800L_MODEM_H
#define SIM800L_MODEM_H

#include "esp_err.h"
#include "esp_modem_api.h"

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

#ifdef __cplusplus
}
#endif

#endif /* SIM800L_MODEM_H */
