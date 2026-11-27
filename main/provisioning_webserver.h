#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Startet den lokalen Provisionierungs-Webserver auf Port 80.
 * @return ESP_OK bei Erfolg, ansonsten Fehlercode.
 */
esp_err_t provisioning_webserver_start(void);

/**
 * @brief Stoppt den lokalen Provisionierungs-Webserver und gibt Ressourcen
 * frei.
 * @return ESP_OK bei Erfolg, ansonsten Fehlercode.
 */
esp_err_t provisioning_webserver_stop(void);

#ifdef __cplusplus
}
#endif
