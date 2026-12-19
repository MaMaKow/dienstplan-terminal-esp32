#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NVS_CFG_WIFI_SSID_MAX_LEN 32
#define NVS_CFG_WIFI_PASSWORD_MAX_LEN 64
#define NVS_CFG_DEVICE_ID_MAX_LEN 64
#define NVS_CFG_BRANCH_ID_MAX_LEN 32
#define NVS_CFG_CLIENT_ID_MAX_LEN 64
#define NVS_CFG_CLIENT_SECRET_MAX_LEN 128
#define NVS_CFG_SERVER_URL_MAX_LEN 128

typedef struct {
  char device_id[NVS_CFG_DEVICE_ID_MAX_LEN + 1];
  char branch_id[NVS_CFG_BRANCH_ID_MAX_LEN + 1];
  char client_id[NVS_CFG_CLIENT_ID_MAX_LEN + 1];
  char client_secret[NVS_CFG_CLIENT_SECRET_MAX_LEN + 1];
} nvs_cfg_device_credentials_t;

/**
 * @brief Initialisiert das NVS-Flash-System (inkl. NVS-Erase bei
 * Versions-/Seitenproblemen).
 */
esp_err_t nvs_config_init(void);

/**
 * @brief Laedt gespeicherte WLAN-STA-Zugangsdaten aus dem NVS.
 *
 * @param ssid         Ausgabepuffer fuer SSID (mind. NVS_CFG_WIFI_SSID_MAX_LEN
 * + 1 Bytes).
 * @param ssid_len     Groesse des SSID-Puffers in Bytes.
 * @param password     Ausgabepuffer fuer Passwort (mind.
 * NVS_CFG_WIFI_PASSWORD_MAX_LEN + 1 Bytes).
 * @param pass_len     Groesse des Passwort-Puffers in Bytes.
 * @param out_found    Wird auf true gesetzt, wenn eine nicht-leere SSID
 * gefunden wurde, sonst false.
 */
esp_err_t nvs_config_load_wifi_sta(char *ssid, size_t ssid_len, char *password,
                                   size_t pass_len, bool *out_found);
/**
 * @brief Laedt gespeicherte Server URL aus dem NVS.
 *
 * @param server_url         Ausgabepuffer fuer URL (mind.
 * NVS_CFG_SERVER_URL_MAX_LEN + 1 Bytes).
 * @param server_url_len     Groesse des URL-Puffers in Bytes.
 * @param out_found    Wird auf true gesetzt, wenn eine nicht-leere URL
 * gefunden wurde, sonst false.
 */
esp_err_t nvs_config_load_server_url(char *server_url, size_t server_url_len,
                                     bool *out_found);
/**
 * @brief Speichert Server URL dauerhaft im NVS.
 */
esp_err_t nvs_config_save_server_url(const char *server_url);

/**
 * @brief Speichert WLAN-STA-Zugangsdaten dauerhaft im NVS.
 */
esp_err_t nvs_config_save_wifi_sta(const char *ssid, const char *password);

/**
 * @brief Loescht gespeicherte WLAN-STA-Zugangsdaten aus dem NVS.
 */
esp_err_t nvs_config_clear_wifi_sta(void);

/**
 * @brief Markiert den Provisionierungsstatus als abgeschlossen oder offen.
 */
esp_err_t nvs_config_set_provisioned(bool provisioned);

/**
 * @brief Prueft, ob das Geraet laut NVS bereits provisioniert ist.
 */
esp_err_t nvs_config_is_provisioned(bool *out_provisioned);

/**
 * @brief Speichert Geraete-ID, Filial-ID und OAuth2-Client-Credentials im NVS.
 */
esp_err_t
nvs_config_save_device_credentials(const nvs_cfg_device_credentials_t *creds);

/**
 * @brief Laedt Geraete-ID, Filial-ID und OAuth2-Client-Credentials aus dem NVS.
 */
esp_err_t
nvs_config_load_device_credentials(nvs_cfg_device_credentials_t *out_creds,
                                   bool *out_found);

#ifdef __cplusplus
}
#endif
