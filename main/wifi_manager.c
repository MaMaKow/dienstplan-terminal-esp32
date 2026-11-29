#include "wifi_manager.h"

#include <stdbool.h>
#include <string.h>

#include "app_state_machine.h"
#include "esp_err.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "nvs_config.h"
#include "softap_config.h"

static const char *TAG = "WIFI_MANAGER";

static bool s_sta_credentials_available = false;

static void post_sm_event(app_event_type_t type) {
  app_event_t ev = {
      .type = type,
  };
  esp_err_t err = app_state_machine_post_event(&ev);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "State-Machine-Event (%d) nicht angenommen: %s",
             (int)type, esp_err_to_name(err));
  }
}

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data) {
  (void)arg;

  if (event_base == WIFI_EVENT) {
    switch (event_id) {
      case WIFI_EVENT_STA_START:
        if (s_sta_credentials_available && !app_state_machine_is_pre_connection_phase()) {
          ESP_LOGI(TAG, "STA gestartet; baue WLAN-Verbindung auf...");
          esp_err_t err = esp_wifi_connect();
          if (err != ESP_OK) {
            ESP_LOGE(TAG, "esp_wifi_connect fehlgeschlagen: %s", esp_err_to_name(err));
          }
        } else {
          ESP_LOGI(TAG, "STA gestartet; kein automatischer Connect (Pre-Connection oder keine Credentials)");
        }
        break;

      case WIFI_EVENT_STA_CONNECTED: {
        const wifi_event_sta_connected_t *connected =
            (const wifi_event_sta_connected_t *)event_data;
        if (connected != NULL) {
          ESP_LOGI(TAG, "Mit AP verbunden (Kanal %u)", connected->channel);
        }
        break;
      }

      case WIFI_EVENT_STA_DISCONNECTED: {
        const wifi_event_sta_disconnected_t *disc =
            (const wifi_event_sta_disconnected_t *)event_data;
        uint8_t reason = (disc != NULL) ? disc->reason : 0;

        if (!app_state_machine_is_pre_connection_phase() && s_sta_credentials_available) {
          ESP_LOGW(TAG, "WLAN getrennt (Grund=%u). Starte Neuverbindung...", reason);
          esp_err_t err = esp_wifi_connect();
          if (err != ESP_OK) {
            ESP_LOGE(TAG, "Neuverbindung fehlgeschlagen: %s", esp_err_to_name(err));
          }
        } else {
          ESP_LOGI(TAG, "STA getrennt (Grund=%u) waehrend Provisioning/Pre-Connection", reason);
        }
        break;
      }

      default:
        break;
    }
    return;
  }

  if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
    const ip_event_got_ip_t *event = (const ip_event_got_ip_t *)event_data;
    if (event != NULL) {
      ESP_LOGI(TAG, "WLAN verbunden; IP=" IPSTR ", GW=" IPSTR,
               IP2STR(&event->ip_info.ip), IP2STR(&event->ip_info.gw));
    } else {
      ESP_LOGI(TAG, "WLAN verbunden (IP erhalten)");
    }
    post_sm_event(APP_EVENT_WIFI_CONNECTED);
  }
}

void wifi_init(void) {
  esp_err_t err = esp_netif_init();
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
    ESP_ERROR_CHECK(err);
  }

  err = esp_event_loop_create_default();
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
    ESP_ERROR_CHECK(err);
  }

  if (esp_netif_create_default_wifi_sta() == NULL) {
    ESP_LOGE(TAG, "Fehler beim Erstellen des default Wi-Fi STA netif");
    return;
  }

  bool pre_conn = app_state_machine_is_pre_connection_phase();
  if (pre_conn) {
    if (esp_netif_create_default_wifi_ap() == NULL) {
      ESP_LOGE(TAG, "Fehler beim Erstellen des default Wi-Fi AP netif");
      return;
    }
  }

  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&cfg));

  ESP_ERROR_CHECK(esp_event_handler_instance_register(
      WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));
  ESP_ERROR_CHECK(esp_event_handler_instance_register(
      IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL));

  char wifi_ssid[NVS_CFG_WIFI_SSID_MAX_LEN + 1] = {0};
  char wifi_passphrase[NVS_CFG_WIFI_PASSWORD_MAX_LEN + 1] = {0};
  bool found = false;

  err = nvs_config_load_wifi_sta(wifi_ssid, sizeof(wifi_ssid),
                                 wifi_passphrase, sizeof(wifi_passphrase),
                                 &found);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "NVS-WLAN-Konfiguration konnte nicht geladen werden: %s",
             esp_err_to_name(err));
    found = false;
  }
  s_sta_credentials_available = found;

  if (pre_conn) {
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));

    wifi_config_t ap_cfg = {0};
    err = softap_config_from_mac(&ap_cfg);
    if (err == ESP_OK) {
      ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));
      post_sm_event(APP_EVENT_SOFT_AP_STARTED);
    } else {
      ESP_LOGE(TAG, "SoftAP-Konfiguration fehlgeschlagen: %s", esp_err_to_name(err));
    }
  } else {
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
  }

  if (found) {
    wifi_config_t sta_cfg = {0};
    strlcpy((char *)sta_cfg.sta.ssid, wifi_ssid, sizeof(sta_cfg.sta.ssid));
    strlcpy((char *)sta_cfg.sta.password, wifi_passphrase, sizeof(sta_cfg.sta.password));
    sta_cfg.sta.threshold.authmode = (wifi_passphrase[0] != '\0') ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_cfg));
    ESP_LOGI(TAG, "STA-Konfiguration aus NVS angewendet (SSID='%s')", wifi_ssid);
  } else {
    ESP_LOGI(TAG, "Keine STA-Zugangsdaten im NVS hinterlegt");
  }

  ESP_ERROR_CHECK(esp_wifi_start());
}