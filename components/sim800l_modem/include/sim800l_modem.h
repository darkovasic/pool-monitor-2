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

#include <stdbool.h>
#include <time.h>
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
 * @brief Wait for GPRS registration (home or roaming).
 *
 * Required before start_ppp(); PPP needs GPRS (CGREG). Not required for
 * reading modem RTC (AT+CCLK); NITZ comes from network (CREG), not GPRS.
 *
 * @return ESP_OK when registered, ESP_ERR_TIMEOUT otherwise
 */
esp_err_t sim800l_modem_wait_network_registration(void);

/**
 * @brief Retry reading modem RTC (NITZ) for up to timeout_sec.
 *
 * NITZ comes from carrier (no internet/data). Run before PPP. If this returns
 * false, use SNTP after PPP as fallback (SNTP uses cellular data).
 *
 * @param[out] out         Filled with modem RTC when valid
 * @param[in]  timeout_sec Max seconds to retry
 * @return true if valid NITZ received, false on timeout
 */
bool sim800l_modem_retry_nitz(struct tm *out, uint32_t timeout_sec);

/**
 * @brief Start PPP (put modem in data mode and dial).
 *
 * Waits for GPRS registration if not already done via wait_network_registration,
 * then switches to data mode. Register for IP_EVENT_PPP_GOT_IP before calling.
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

/**
 * @brief Power down modem (AT+CPOWD=1).
 *
 * Stops PPP first if in data mode. Modem will power off; DCE/netif become
 * invalid. Call before deep sleep to save power.
 *
 * @return ESP_OK on success
 */
esp_err_t sim800l_modem_power_down(void);

/**
 * @brief Get battery status (voltage, charge status, battery level).
 *
 * Uses AT+CBC via esp_modem. Call only when modem is in command mode.
 *
 * @param[out] voltage_mv  Voltage in millivolts
 * @param[out] bcs         Charge status: -1=NA, 0=not charging, 1=charging, 2=charging done
 * @param[out] bcl         Battery level 1-100%, or -1 if NA
 * @return ESP_OK on success
 */
esp_err_t sim800l_modem_get_battery_status(int *voltage_mv, int *bcs, int *bcl);

/**
 * @brief Get modem RTC date/time from AT+CCLK.
 *
 * Time is valid only after network registration and NITZ sync (if supported).
 * Use mktime() to convert to time_t if needed.
 *
 * @param[out] out  struct tm filled with date/time (timezone not applied)
 * @return ESP_OK on success
 */
esp_err_t sim800l_modem_get_datetime(struct tm *out);

#ifdef __cplusplus
}
#endif

#endif /* SIM800L_MODEM_H */
