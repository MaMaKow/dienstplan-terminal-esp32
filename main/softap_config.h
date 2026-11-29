/**
 * @file softap_config.h
 * @brief Erzeugung und Verwaltung der SoftAP-Zugangsdaten des Provisioning-APs.
 *
 * Die Zugangsdaten werden beim ersten Zugriff einmalig erzeugt (SSID aus der
 * MAC, Passphrase zufällig) und danach unverändert gehalten, bis
 * softap_config_invalidate() aufgerufen wird. Alle Funktionen sind
 * thread-sicher und aus beliebigen Tasks aufrufbar (nicht aus ISRs).
 */
#pragma once

#include <stddef.h>

#include "esp_err.h"
#include "esp_wifi.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Puffergröße für die SSID inkl. '\0' (max. 32 Zeichen laut IEEE 802.11). */
#define SOFTAP_SSID_BUF_SIZE 33
/** Puffergröße für die Passphrase inkl. '\0' (WPA2: 8..63 ASCII-Zeichen). */
#define SOFTAP_PASSPHRASE_BUF_SIZE 64

/**
 * @brief Befüllt eine wifi_config_t für den SoftAP (WIFI_IF_AP).
 *
 * Erzeugt die Zugangsdaten beim ersten Aufruf; jeder weitere Aufruf liefert
 * dieselben Werte, bis softap_config_invalidate() aufgerufen wurde.
 * Bei einem Fehler bleibt @p ap_cfg unverändert.
 *
 * @param[out] ap_cfg Zielstruktur, darf nicht NULL sein.
 * @return ESP_OK, ESP_ERR_INVALID_ARG, ESP_ERR_INVALID_STATE (parallel
 *         invalidiert) oder ein Fehler von esp_read_mac().
 */
esp_err_t softap_config_from_mac(wifi_config_t *ap_cfg);

/**
 * @brief Kopiert die aktuellen Zugangsdaten in Aufruferpuffer (z. B. fürs
 *        e-Paper).
 *
 * Bei jedem Fehler werden beide Puffer auf einen leeren String gesetzt.
 *
 * @param[out] ssid     Zielpuffer SSID (empfohlen: SOFTAP_SSID_BUF_SIZE).
 * @param[in]  ssid_len Größe von @p ssid in Bytes.
 * @param[out] pass     Zielpuffer Passphrase (empfohlen:
 *                      SOFTAP_PASSPHRASE_BUF_SIZE).
 * @param[in]  pass_len Größe von @p pass in Bytes.
 * @return ESP_OK, ESP_ERR_INVALID_ARG, ESP_ERR_INVALID_STATE (noch keine
 *         Zugangsdaten erzeugt) oder ESP_ERR_INVALID_SIZE (Puffer zu klein).
 */
esp_err_t softap_config_get_credentials(char *ssid, size_t ssid_len, char *pass,
                                        size_t pass_len);

/**
 * @brief Löscht die Zugangsdaten aus dem RAM.
 *
 * Der nächste Aufruf von softap_config_from_mac() erzeugt eine neue
 * Passphrase. Sinnvoll nach abgeschlossener Provisionierung oder vor einem
 * erneuten Rückfall in den AP-Modus.
 */
void softap_config_invalidate(void);

#ifdef __cplusplus
}
#endif
