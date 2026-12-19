#include "wifi_manager.h"

#include <stdbool.h>
#include <string.h>

#include "app_state_machine.h"
#include "esp_err.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_ip_addr.h"
#include "esp_netif_types.h"
#include "esp_wifi.h"
#include "esp_wifi_types_generic.h"
#include "lwip/ip_addr.h"
#include "nvs_config.h"
#include "softap_config.h"

static const char *TAG = "WIFI_MANAGER";

static volatile bool s_sta_credentials_available = false;
static volatile bool s_sta_has_ip = false;
static int s_retry_count = 0;

#define WIFI_MAX_RETRIES 5

static void post_state_machine_event(app_event_type_t type) {
  app_event_t ev = {
      .type = type,
  };
  esp_err_t err = app_state_machine_post_event(&ev);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "State-Machine-Event (%d) nicht angenommen: %s", (int)type,
             esp_err_to_name(err));
  }
}

// Holt SSID und Passphrase aus dem NVS und legt sie in die Variable out. Gibt
// true zurück, wenn im NVS Zugangsdaten liegen. Gibt false zurück, wenn keine
// Zugangsdaten gefunden werden.
static bool load_sta_config_from_nvs(wifi_config_t *out) {
  char ssid[NVS_CFG_WIFI_SSID_MAX_LEN + 1] = {0};
  char passphrase[NVS_CFG_WIFI_PASSWORD_MAX_LEN + 1] = {0};
  bool found = false;

  esp_err_t nvs_load_err = nvs_config_load_wifi_sta(
      ssid, sizeof(ssid), passphrase, sizeof(passphrase), &found);

  if (ESP_OK != nvs_load_err) {
    ESP_LOGW(TAG, "NVS-WLAN-Konfiguration konnte nicht geladen werden: %s",
             esp_err_to_name(nvs_load_err));
    return false;
  }
  if (!found) {
    return false;
  }

  memset(out, 0, sizeof(*out));
  strlcpy((char *)out->sta.ssid, ssid, sizeof(out->sta.ssid));
  strlcpy((char *)out->sta.password, passphrase, sizeof(out->sta.password));
  out->sta.threshold.authmode =
      (passphrase[0] != '\0') ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
  ESP_LOGI(TAG, "STA-Konfiguration aus NVS geladen (SSID='%s')", ssid);
  return true;
}

static esp_err_t apply_sta_config_from_nvs(void) {
  wifi_config_t wifi_config;
  if (!load_sta_config_from_nvs(&wifi_config)) {
    s_sta_credentials_available = false;
    return ESP_ERR_NOT_FOUND;
  }
  esp_err_t set_config_err = esp_wifi_set_config(WIFI_IF_STA, &wifi_config);
  if (ESP_OK != set_config_err) {
    ESP_LOGE(TAG, "esp_wifi_set_config(STA): %s",
             esp_err_to_name(set_config_err));
    s_sta_credentials_available = false;
    return set_config_err;
  }
  s_sta_credentials_available = true;
  return ESP_OK;
}

esp_err_t wifi_manager_connect(void) {
  esp_err_t apply_config_err = apply_sta_config_from_nvs();
  if (ESP_OK != apply_config_err) {
    post_state_machine_event(APP_EVENT_WIFI_FAILED);
    return apply_config_err;
  }
  // Wenn schon verbunden(Reprovisioning): Erste trennen, damit neue
  // Konfiguration greift. Beim ersten Mal existiert keine Verbindung. Das
  // produziert aber keinen Fehler.
  esp_err_t disconnect_err = esp_wifi_disconnect();
  if (ESP_OK != disconnect_err && ESP_ERR_WIFI_NOT_CONNECT != disconnect_err) {

    ESP_LOGW(TAG, "Konnte bestehende WLAN-Verbindung nicht trennen (Grund: %s)",
             esp_err_to_name(disconnect_err));
  }
  s_retry_count = 0;
  s_sta_has_ip = false;

  esp_err_t connect_err = esp_wifi_connect();
  if (ESP_OK != connect_err) {
    ESP_LOGE(TAG, "esp_wifi_connect: %s", esp_err_to_name(connect_err));
    post_state_machine_event(APP_EVENT_WIFI_FAILED);
    return connect_err;
  }
  return ESP_OK;
}

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data) {
  (void)arg;

  if (event_base == WIFI_EVENT) {
    switch (event_id) {
    case WIFI_EVENT_STA_START:
      if (s_sta_credentials_available &&
          !app_state_machine_is_pre_connection_phase()) {
        ESP_LOGI(TAG, "STA gestartet; baue WLAN-Verbindung auf...");
        esp_err_t err = esp_wifi_connect();
        if (err != ESP_OK) {
          ESP_LOGE(TAG, "esp_wifi_connect fehlgeschlagen: %s",
                   esp_err_to_name(err));
        }
      } else {
        ESP_LOGI(TAG, "STA gestartet; kein automatischer Connect "
                      "(Pre-Connection oder keine Credentials)");
      }
      break;

    case WIFI_EVENT_AP_STACONNECTED: {
      const wifi_event_ap_staconnected_t *connected =
          (const wifi_event_ap_staconnected_t *)event_data;
      if (connected != NULL) {
        ESP_LOGI(
            TAG,
            "Mit STA verbunden (aid %u) (mac %02x:%02x:%02x:%02x:%02x:%02x)",
            connected->aid, connected->mac[0], connected->mac[1],
            connected->mac[2], connected->mac[3], connected->mac[4],
            connected->mac[5]);
      }
      break;
    }

    case WIFI_EVENT_AP_STADISCONNECTED: {
      const wifi_event_ap_stadisconnected_t *disconnected =
          (const wifi_event_ap_stadisconnected_t *)event_data;
      if (disconnected != NULL) {
        ESP_LOGI(
            TAG,
            "Von STA getrennt (reason %u) (mac %02x:%02x:%02x:%02x:%02x:%02x)",
            disconnected->reason, disconnected->mac[0], disconnected->mac[1],
            disconnected->mac[2], disconnected->mac[3], disconnected->mac[4],
            disconnected->mac[5]);
      }
      break;
    }

    case WIFI_EVENT_STA_CONNECTED: {
      const wifi_event_sta_connected_t *connected =
          (const wifi_event_sta_connected_t *)event_data;
      if (connected != NULL) {
        ESP_LOGI(TAG, "Mit AP verbunden (Kanal %u)", connected->channel);
      }
      break;
    }

    case WIFI_EVENT_STA_DISCONNECTED: {
      const wifi_event_sta_disconnected_t *disconnected =
          (const wifi_event_sta_disconnected_t *)event_data;
      uint8_t reason = (disconnected != NULL) ? disconnected->reason : 0;

      s_sta_has_ip = false;
      if (app_state_machine_is_pre_connection_phase() ||
          !s_sta_credentials_available) {
        ESP_LOGI(TAG, "STA getrennt (Grund=%u) waehrend Provisioning", reason);
        break;
      }

      // Passphrase wird durch retry nicht besser.
      if (WIFI_REASON_AUTH_FAIL == reason ||
          WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT == reason ||
          WIFI_REASON_NO_AP_FOUND == reason) {
        ESP_LOGE(TAG, "Verbindung endgueltig gescheitert (Grund=%u)", reason);
        post_state_machine_event(APP_EVENT_WIFI_FAILED);
        break;
      }

      if (++s_retry_count > WIFI_MAX_RETRIES) {
        ESP_LOGE(TAG, "Max retries (%d) erreicht; gebe auf.", WIFI_MAX_RETRIES);
        s_retry_count = 0;
        post_state_machine_event(APP_EVENT_WIFI_FAILED);
        break;
      }

      ESP_LOGW(TAG, "WLAN getrennt (Grund: %u). Retry %d/%d", reason,
               s_retry_count, WIFI_MAX_RETRIES);
      esp_err_t connect_err = esp_wifi_connect();
      if (ESP_OK != connect_err) {
        ESP_LOGE(TAG, "Retry Connect: %s", esp_err_to_name(connect_err));
      }
      break;
    }

    default:
      break;
    }
    return;
  }

  if (event_base == IP_EVENT) {
    switch (event_id) {

    case IP_EVENT_STA_GOT_IP: {
      s_sta_has_ip = true;
      s_retry_count = 0;
      const ip_event_got_ip_t *event = (const ip_event_got_ip_t *)event_data;
      if (event != NULL) {
        ESP_LOGI(TAG, "WLAN verbunden; IP=" IPSTR ", GW=" IPSTR,
                 IP2STR(&event->ip_info.ip), IP2STR(&event->ip_info.gw));
      } else {
        ESP_LOGI(TAG, "WLAN verbunden (IP erhalten)");
      }
      post_state_machine_event(APP_EVENT_WIFI_CONNECTED);
      break;
    }

    case IP_EVENT_AP_STAIPASSIGNED: {
      const ip_event_ap_staipassigned_t *ip_event_ap_staipassigned =
          (const ip_event_ap_staipassigned_t *)event_data;
      if (ip_event_ap_staipassigned != NULL) {
        ESP_LOGI(TAG,
                 "IP assigned to STA (ip %d.%d.%d.%d) (mac "
                 "%02x:%02x:%02x:%02x:%02x:%02x)",
                 IP2STR(&ip_event_ap_staipassigned->ip),
                 ip_event_ap_staipassigned->mac[0],
                 ip_event_ap_staipassigned->mac[1],
                 ip_event_ap_staipassigned->mac[2],
                 ip_event_ap_staipassigned->mac[3],
                 ip_event_ap_staipassigned->mac[4],
                 ip_event_ap_staipassigned->mac[5]);
      }
      break;
    }
    }
  }
  return;
}

void wifi_init(void) {
  esp_err_t init_err = esp_netif_init();
  if (init_err != ESP_OK && init_err != ESP_ERR_INVALID_STATE) {
    ESP_ERROR_CHECK(init_err);
  }

  esp_err_t event_loop_err = esp_event_loop_create_default();
  if (event_loop_err != ESP_OK && event_loop_err != ESP_ERR_INVALID_STATE) {
    ESP_ERROR_CHECK(event_loop_err);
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
  ESP_ERROR_CHECK(esp_event_handler_instance_register(
      IP_EVENT, IP_EVENT_AP_STAIPASSIGNED, &wifi_event_handler, NULL, NULL));

  if (pre_conn) {
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));

    wifi_config_t ap_cfg = {0};
    esp_err_t config_err = softap_config_from_mac(&ap_cfg);
    if (config_err == ESP_OK) {
      ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));
      post_state_machine_event(APP_EVENT_SOFT_AP_STARTED);
    } else {
      ESP_LOGE(TAG, "SoftAP-Konfiguration fehlgeschlagen: %s",
               esp_err_to_name(config_err));
    }
  } else {
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
  }
  // STA-Config aus NVS anwenden, falls vorhanden.
  // Rückgabe ignorieren: Erststart ohne Credentials ist kein Fehler.
  (void)apply_sta_config_from_nvs();

  ESP_ERROR_CHECK(esp_wifi_start());
}
bool wifi_is_connected(void) { return s_sta_has_ip; }
