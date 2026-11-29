/**
 * @file softap_config.c
 * @brief Zugangsdaten des Provisioning-SoftAPs (siehe softap_config.h).
 *
 * Designentscheidungen:
 *  - SSID: Präfix + letzte 2 MAC-Bytes (eindeutig, auf dem Gerät ablesbar).
 *  - Passphrase: zufällig (esp_fill_random), 8 Zeichen aus einem 32er-
 *    Alphabet ohne verwechselbare Zeichen (60 Bit Entropie, kein Modulo-Bias).
 *    Sie wird NICHT aus der MAC abgeleitet und NICHT geloggt.
 *  - Gemeinsamer Zustand (s_creds, s_creds_valid) liegt hinter einem Spinlock.
 *    Geschrieben wird nur beim ersten Erzeugen und in invalidate(); die
 *    kritischen Abschnitte sind reine memcpy/Flag-Zugriffe (< 100 Bytes).
 *  - Erzeugung und Formatierung laufen außerhalb des Locks; konkurrierende
 *    Erstaufrufer erzeugen beide, genau einer gewinnt, beide lesen danach
 *    denselben Satz Daten.
 *  - Temporäre Kopien mit Geheimnissen werden vor dem Verlassen gelöscht.
 */
#include "softap_config.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"

static const char *TAG = "SOFTAP_CONFIG";

#define SOFTAP_SSID_PREFIX "Dienstplan-Terminal"

#ifndef SOFTAP_PASSPHRASE_LEN
#define SOFTAP_PASSPHRASE_LEN 8 /* WPA2: 8..63 */
#endif
#ifndef SOFTAP_CHANNEL
#define SOFTAP_CHANNEL 1 /* im APSTA-Betrieb folgt der AP dem STA-Kanal */
#endif
#ifndef SOFTAP_MAX_CONNECTIONS
#define SOFTAP_MAX_CONNECTIONS 4
#endif

/* SSID = Präfix + '-' + 4 Hex-Zeichen */
_Static_assert(sizeof(SOFTAP_SSID_PREFIX) - 1 + 5 < SOFTAP_SSID_BUF_SIZE,
               "SSID passt nicht in den Puffer");
_Static_assert(SOFTAP_PASSPHRASE_LEN >= 8 && SOFTAP_PASSPHRASE_LEN <= 63,
               "WPA2-Passphrase muss 8..63 Zeichen lang sein");
_Static_assert(SOFTAP_PASSPHRASE_LEN < SOFTAP_PASSPHRASE_BUF_SIZE,
               "Passphrase passt nicht in den Puffer");

typedef struct {
  char ssid[SOFTAP_SSID_BUF_SIZE];
  char passphrase[SOFTAP_PASSPHRASE_BUF_SIZE];
} softap_creds_t;

/* Gemeinsamer Zustand, ausschließlich unter s_lock zugreifen. */
static softap_creds_t s_creds;
static bool s_creds_valid = false;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;

/* Löschen, das der Compiler nicht wegoptimieren darf. */
static void secure_zero(void *p, size_t n) {
  volatile uint8_t *v = (volatile uint8_t *)p;
  while (n--) {
    *v++ = 0;
  }
}

static esp_err_t generate_credentials(softap_creds_t *out) {
  /* Genau 32 Zeichen: 5 Bit pro Zeichen, daher kein Modulo-Bias.
   * Ohne 0/O, 1/I/l für gute Ablesbarkeit auf dem Display. */
  static const char alphabet[] = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ";
  _Static_assert(sizeof(alphabet) == 32 + 1, "Alphabet muss 32 Zeichen haben");

  uint8_t mac[6];
  esp_err_t err = esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "MAC lesen fehlgeschlagen: %s", esp_err_to_name(err));
    return err;
  }

  int n = snprintf(out->ssid, sizeof(out->ssid), SOFTAP_SSID_PREFIX "-%02X%02X",
                   mac[4], mac[5]);
  if (n < 0 || (size_t)n >= sizeof(out->ssid)) {
    return ESP_ERR_INVALID_SIZE;
  }

  uint8_t rnd[SOFTAP_PASSPHRASE_LEN];
  esp_fill_random(rnd, sizeof(rnd));
  for (size_t i = 0; i < sizeof(rnd); i++) {
    out->passphrase[i] = alphabet[rnd[i] & 0x1F];
  }
  out->passphrase[SOFTAP_PASSPHRASE_LEN] = '\0';
  secure_zero(rnd, sizeof(rnd));

  return ESP_OK;
}

/* Erzeugt die Zugangsdaten, falls noch nicht vorhanden. */
static esp_err_t ensure_credentials(void) {
  portENTER_CRITICAL(&s_lock);
  bool valid = s_creds_valid;
  portEXIT_CRITICAL(&s_lock);
  if (valid) {
    return ESP_OK;
  }

  softap_creds_t fresh;
  esp_err_t err = generate_credentials(&fresh);
  if (err == ESP_OK) {
    portENTER_CRITICAL(&s_lock);
    if (!s_creds_valid) { /* erster Schreiber gewinnt */
      memcpy(&s_creds, &fresh, sizeof(s_creds));
      s_creds_valid = true;
    }
    portEXIT_CRITICAL(&s_lock);
  }
  secure_zero(&fresh, sizeof(fresh));
  return err;
}

/* Atomarer Schnappschuss der aktuellen Zugangsdaten. */
static esp_err_t snapshot_credentials(softap_creds_t *out) {
  esp_err_t err = ESP_ERR_INVALID_STATE;
  portENTER_CRITICAL(&s_lock);
  if (s_creds_valid) {
    memcpy(out, &s_creds, sizeof(*out));
    err = ESP_OK;
  }
  portEXIT_CRITICAL(&s_lock);
  return err;
}

esp_err_t softap_config_from_mac(wifi_config_t *ap_cfg) {
  if (ap_cfg == NULL) {
    return ESP_ERR_INVALID_ARG;
  }

  esp_err_t err = ensure_credentials();
  if (err != ESP_OK) {
    return err;
  }

  softap_creds_t creds;
  err = snapshot_credentials(&creds);
  if (err != ESP_OK) {
    return err; /* parallel invalidiert */
  }

  /* Lokal aufbauen, damit *ap_cfg bei Fehlern unangetastet bleibt. */
  wifi_config_t cfg = {0};
  size_t ssid_len = strlen(creds.ssid);
  size_t pass_len = strlen(creds.passphrase);
  memcpy(cfg.ap.ssid, creds.ssid, ssid_len);
  cfg.ap.ssid_len = (uint8_t)ssid_len;
  memcpy(cfg.ap.password, creds.passphrase, pass_len + 1);
  cfg.ap.channel = SOFTAP_CHANNEL;
  cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
  cfg.ap.max_connection = SOFTAP_MAX_CONNECTIONS;
  cfg.ap.pmf_cfg.capable = true;
  cfg.ap.pmf_cfg.required = false;

  memcpy(ap_cfg, &cfg, sizeof(*ap_cfg));

  /* Bewusst nur die SSID loggen, niemals die Passphrase. */
  ESP_LOGI(TAG, "SoftAP konfiguriert: SSID='%s'", creds.ssid);

  secure_zero(&creds, sizeof(creds));
  secure_zero(&cfg, sizeof(cfg));
  return ESP_OK;
}

esp_err_t softap_config_get_credentials(char *ssid, size_t ssid_len, char *pass,
                                        size_t pass_len) {
  if (ssid == NULL || ssid_len == 0 || pass == NULL || pass_len == 0) {
    return ESP_ERR_INVALID_ARG;
  }
  /* Keine halb gefüllten oder alten Daten in Aufruferpuffern hinterlassen. */
  ssid[0] = '\0';
  pass[0] = '\0';

  softap_creds_t creds;
  esp_err_t err = snapshot_credentials(&creds);
  if (err != ESP_OK) {
    return err;
  }

  size_t n_ssid = strlen(creds.ssid);
  size_t n_pass = strlen(creds.passphrase);
  if (n_ssid >= ssid_len || n_pass >= pass_len) {
    err = ESP_ERR_INVALID_SIZE;
  } else {
    memcpy(ssid, creds.ssid, n_ssid + 1);
    memcpy(pass, creds.passphrase, n_pass + 1);
  }

  secure_zero(&creds, sizeof(creds));
  return err;
}

void softap_config_invalidate(void) {
  portENTER_CRITICAL(&s_lock);
  secure_zero(&s_creds, sizeof(s_creds));
  s_creds_valid = false;
  portEXIT_CRITICAL(&s_lock);
}
