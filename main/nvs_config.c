#include "nvs_config.h"

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"
#include <string.h>

static const char *TAG = "NVS_CONFIG";

static const char *NVS_NS_WIFI = "wifi_cfg";
static const char *NVS_KEY_SSID = "sta_ssid";
static const char *NVS_KEY_PASS = "sta_pass";
static const char *NVS_KEY_SERVER_URL = "server_url";

static const char *NVS_NS_PROV = "prov_cfg";
static const char *NVS_KEY_PROVISIONED = "provisioned";
static const char *NVS_KEY_DEVICE_ID = "device_id";
static const char *NVS_KEY_BRANCH_ID = "branch_id";
static const char *NVS_KEY_CLIENT_ID = "client_id";
static const char *NVS_KEY_CLIENT_SECRET = "client_secret";

static esp_err_t read_str_or_empty(nvs_handle_t handle, const char *key,
                                   char *dst, size_t dst_len,
                                   bool *out_exists) {
  if (dst == NULL || dst_len == 0) {
    return ESP_ERR_INVALID_ARG;
  }
  dst[0] = '\0';
  if (out_exists != NULL) {
    *out_exists = false;
  }

  size_t required_len = 0;
  esp_err_t err = nvs_get_str(handle, key, NULL, &required_len);
  if (err == ESP_ERR_NVS_NOT_FOUND) {
    return ESP_OK;
  }
  if (err != ESP_OK) {
    return err;
  }
  if (required_len == 0) {
    return ESP_OK;
  }
  if (required_len > dst_len) {
    ESP_LOGE(TAG,
             "NVS-Schluessel '%s' benoetigt %u Bytes, Puffer hat nur %u Bytes",
             key, (unsigned)required_len, (unsigned)dst_len);
    return ESP_ERR_NVS_INVALID_LENGTH;
  }

  err = nvs_get_str(handle, key, dst, &required_len);
  if (err != ESP_OK) {
    return err;
  }
  dst[dst_len - 1] = '\0';

  if (out_exists != NULL && dst[0] != '\0') {
    *out_exists = true;
  }
  return ESP_OK;
}

esp_err_t nvs_config_init(void) {
  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES ||
      err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_LOGW(TAG, "NVS wird neu initialisiert (%s)", esp_err_to_name(err));
    ESP_ERROR_CHECK(nvs_flash_erase());
    err = nvs_flash_init();
  }
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "nvs_flash_init fehlgeschlagen: %s", esp_err_to_name(err));
    return err;
  }
  ESP_LOGI(TAG, "NVS erfolgreich initialisiert");
  return ESP_OK;
}

esp_err_t nvs_config_load_server_url(char *server_url, size_t server_url_len,
                                     bool *out_found) {
  if (server_url == NULL || server_url_len == 0 || out_found == NULL) {
    return ESP_ERR_INVALID_ARG;
  }

  server_url[0] = '\0';
  *out_found = false;

  nvs_handle_t handle;
  esp_err_t err = nvs_open(NVS_NS_WIFI, NVS_READONLY, &handle);
  if (err == ESP_ERR_NVS_NOT_FOUND) {
    ESP_LOGI(TAG, "Noch keine Server URL Konfiguration im NVS vorhanden");
    return ESP_OK;
  }
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Fehler beim Oeffnen von Namespace '%s': %s", NVS_NS_WIFI,
             esp_err_to_name(err));
    return err;
  }

  bool has_server_url = false;
  err = read_str_or_empty(handle, NVS_KEY_SERVER_URL, server_url,
                          server_url_len, &has_server_url);

  nvs_close(handle);

  if (err != ESP_OK) {
    server_url[0] = '\0';
    return err;
  }

  *out_found = has_server_url;
  ESP_LOGI(TAG, "Server URL-Konfiguration geladen: vorhanden=%s",
           *out_found ? "ja" : "nein");
  return ESP_OK;
}

esp_err_t nvs_config_load_wifi_sta(char *ssid, size_t ssid_len, char *password,
                                   size_t pass_len, bool *out_found) {
  if (ssid == NULL || ssid_len == 0 || password == NULL || pass_len == 0 ||
      out_found == NULL) {
    return ESP_ERR_INVALID_ARG;
  }

  ssid[0] = '\0';
  password[0] = '\0';
  *out_found = false;

  nvs_handle_t handle;
  esp_err_t err = nvs_open(NVS_NS_WIFI, NVS_READONLY, &handle);
  if (err == ESP_ERR_NVS_NOT_FOUND) {
    ESP_LOGI(TAG, "Noch keine WLAN-STA-Konfiguration im NVS vorhanden");
    return ESP_OK;
  }
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Fehler beim Oeffnen von Namespace '%s': %s", NVS_NS_WIFI,
             esp_err_to_name(err));
    return err;
  }

  bool has_ssid = false;
  err = read_str_or_empty(handle, NVS_KEY_SSID, ssid, ssid_len, &has_ssid);
  if (err == ESP_OK) {
    err = read_str_or_empty(handle, NVS_KEY_PASS, password, pass_len, NULL);
  }

  nvs_close(handle);

  if (err != ESP_OK) {
    ssid[0] = '\0';
    password[0] = '\0';
    return err;
  }

  *out_found = has_ssid;
  ESP_LOGI(TAG, "WLAN-STA-Konfiguration geladen: vorhanden=%s",
           *out_found ? "ja" : "nein");
  return ESP_OK;
}

esp_err_t nvs_config_save_server_url(const char *server_url) {
  if (NULL == server_url) {
    return ESP_ERR_INVALID_ARG;
  }

  size_t url_len = strnlen(server_url, NVS_CFG_SERVER_URL_MAX_LEN + 1);

  if (url_len > NVS_CFG_SERVER_URL_MAX_LEN) {
    ESP_LOGE(TAG, "Ungueltige Server_URL-Laenge: %u", (unsigned)url_len);
    return ESP_ERR_INVALID_ARG;
  }

  nvs_handle_t handle;
  esp_err_t err = nvs_open(NVS_NS_WIFI, NVS_READWRITE, &handle);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Fehler beim Oeffnen von Namespace '%s' zum Schreiben: %s",
             NVS_NS_WIFI, esp_err_to_name(err));
    return err;
  }

  err = nvs_set_str(handle, NVS_KEY_SERVER_URL, server_url);
  if (err == ESP_OK) {
    err = nvs_commit(handle);
  }

  nvs_close(handle);

  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Speichern der Server-URL fehlgeschlagen: %s",
             esp_err_to_name(err));
    return err;
  }

  ESP_LOGI(TAG, "Server-URL '%s' im NVS gespeichert", server_url);
  return ESP_OK;
}

esp_err_t nvs_config_save_wifi_sta(const char *ssid, const char *password) {
  if (ssid == NULL || password == NULL) {
    return ESP_ERR_INVALID_ARG;
  }

  size_t ssid_len = strnlen(ssid, NVS_CFG_WIFI_SSID_MAX_LEN + 1);
  size_t pass_len = strnlen(password, NVS_CFG_WIFI_PASSWORD_MAX_LEN + 1);

  if (ssid_len == 0 || ssid_len > NVS_CFG_WIFI_SSID_MAX_LEN) {
    ESP_LOGE(TAG, "Ungueltige WLAN-SSID-Laenge: %u", (unsigned)ssid_len);
    return ESP_ERR_INVALID_ARG;
  }
  if (pass_len > NVS_CFG_WIFI_PASSWORD_MAX_LEN) {
    ESP_LOGE(TAG, "Ungueltige WLAN-Passwort-Laenge: %u", (unsigned)pass_len);
    return ESP_ERR_INVALID_ARG;
  }

  nvs_handle_t handle;
  esp_err_t err = nvs_open(NVS_NS_WIFI, NVS_READWRITE, &handle);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Fehler beim Oeffnen von Namespace '%s' zum Schreiben: %s",
             NVS_NS_WIFI, esp_err_to_name(err));
    return err;
  }

  err = nvs_set_str(handle, NVS_KEY_SSID, ssid);
  if (err == ESP_OK) {
    err = nvs_set_str(handle, NVS_KEY_PASS, password);
  }
  if (err == ESP_OK) {
    err = nvs_commit(handle);
  }

  nvs_close(handle);

  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Speichern der WLAN-STA-Zugangsdaten fehlgeschlagen: %s",
             esp_err_to_name(err));
    return err;
  }

  ESP_LOGI(TAG, "WLAN-STA-Zugangsdaten fuer SSID='%s' im NVS gespeichert",
           ssid);
  return ESP_OK;
}

esp_err_t nvs_config_clear_wifi_sta(void) {
  nvs_handle_t handle;
  esp_err_t err = nvs_open(NVS_NS_WIFI, NVS_READWRITE, &handle);
  if (err == ESP_ERR_NVS_NOT_FOUND) {
    return ESP_OK;
  }
  if (err != ESP_OK) {
    return err;
  }

  err = nvs_erase_key(handle, NVS_KEY_SSID);
  if (err == ESP_ERR_NVS_NOT_FOUND) {
    err = ESP_OK;
  }
  if (err == ESP_OK) {
    esp_err_t pass_err = nvs_erase_key(handle, NVS_KEY_PASS);
    if (pass_err != ESP_OK && pass_err != ESP_ERR_NVS_NOT_FOUND) {
      err = pass_err;
    }
  }
  if (err == ESP_OK) {
    err = nvs_commit(handle);
  }

  nvs_close(handle);

  if (err == ESP_OK) {
    ESP_LOGI(TAG, "WLAN-STA-Zugangsdaten aus NVS geloescht");
  }
  return err;
}

esp_err_t nvs_config_set_provisioned(bool provisioned) {
  nvs_handle_t handle;
  esp_err_t err = nvs_open(NVS_NS_PROV, NVS_READWRITE, &handle);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Fehler beim Oeffnen von Namespace '%s': %s", NVS_NS_PROV,
             esp_err_to_name(err));
    return err;
  }

  uint8_t val = provisioned ? 1 : 0;
  err = nvs_set_u8(handle, NVS_KEY_PROVISIONED, val);
  if (err == ESP_OK) {
    err = nvs_commit(handle);
  }

  nvs_close(handle);

  if (err == ESP_OK) {
    ESP_LOGI(TAG, "Provisionierungsstatus gespeichert: %s",
             provisioned ? "true" : "false");
  }
  return err;
}

esp_err_t nvs_config_is_provisioned(bool *out_provisioned) {
  if (out_provisioned == NULL) {
    return ESP_ERR_INVALID_ARG;
  }
  *out_provisioned = false;

  nvs_handle_t handle;
  esp_err_t err = nvs_open(NVS_NS_PROV, NVS_READONLY, &handle);
  if (err == ESP_ERR_NVS_NOT_FOUND) {
    return ESP_OK;
  }
  if (err != ESP_OK) {
    return err;
  }

  uint8_t val = 0;
  err = nvs_get_u8(handle, NVS_KEY_PROVISIONED, &val);
  nvs_close(handle);

  if (err == ESP_ERR_NVS_NOT_FOUND) {
    return ESP_OK;
  }
  if (err != ESP_OK) {
    return err;
  }

  *out_provisioned = (val != 0);
  return ESP_OK;
}

esp_err_t
nvs_config_save_device_credentials(const nvs_cfg_device_credentials_t *creds) {
  if (creds == NULL) {
    return ESP_ERR_INVALID_ARG;
  }
  if (creds->client_id[0] == '\0' || creds->client_secret[0] == '\0') {
    ESP_LOGE(TAG, "client_id oder client_secret darf nicht leer sein");
    return ESP_ERR_INVALID_ARG;
  }

  nvs_handle_t handle;
  esp_err_t err = nvs_open(NVS_NS_PROV, NVS_READWRITE, &handle);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Fehler beim Oeffnen von Namespace '%s': %s", NVS_NS_PROV,
             esp_err_to_name(err));
    return err;
  }

  err = nvs_set_str(handle, NVS_KEY_DEVICE_ID, creds->device_id);
  if (err == ESP_OK) {
    err = nvs_set_str(handle, NVS_KEY_BRANCH_ID, creds->branch_id);
  }
  if (err == ESP_OK) {
    err = nvs_set_str(handle, NVS_KEY_CLIENT_ID, creds->client_id);
  }
  if (err == ESP_OK) {
    err = nvs_set_str(handle, NVS_KEY_CLIENT_SECRET, creds->client_secret);
  }
  if (err == ESP_OK) {
    err = nvs_commit(handle);
  }

  nvs_close(handle);

  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Speichern der Geraete-Credentials fehlgeschlagen: %s",
             esp_err_to_name(err));
    return err;
  }

  ESP_LOGI(TAG, "Geraete-Credentials fuer device_id='%s' im NVS gespeichert",
           creds->device_id);
  return ESP_OK;
}

esp_err_t
nvs_config_load_device_credentials(nvs_cfg_device_credentials_t *out_creds,
                                   bool *out_found) {
  if (out_creds == NULL || out_found == NULL) {
    return ESP_ERR_INVALID_ARG;
  }

  memset(out_creds, 0, sizeof(*out_creds));
  *out_found = false;

  nvs_handle_t handle;
  esp_err_t err = nvs_open(NVS_NS_PROV, NVS_READONLY, &handle);
  if (err == ESP_ERR_NVS_NOT_FOUND) {
    return ESP_OK;
  }
  if (err != ESP_OK) {
    return err;
  }

  bool has_client_id = false;
  bool has_client_secret = false;

  err = read_str_or_empty(handle, NVS_KEY_DEVICE_ID, out_creds->device_id,
                          sizeof(out_creds->device_id), NULL);
  if (err == ESP_OK) {
    err = read_str_or_empty(handle, NVS_KEY_BRANCH_ID, out_creds->branch_id,
                            sizeof(out_creds->branch_id), NULL);
  }
  if (err == ESP_OK) {
    err = read_str_or_empty(handle, NVS_KEY_CLIENT_ID, out_creds->client_id,
                            sizeof(out_creds->client_id), &has_client_id);
  }
  if (err == ESP_OK) {
    err = read_str_or_empty(
        handle, NVS_KEY_CLIENT_SECRET, out_creds->client_secret,
        sizeof(out_creds->client_secret), &has_client_secret);
  }

  nvs_close(handle);

  if (err != ESP_OK) {
    memset(out_creds, 0, sizeof(*out_creds));
    return err;
  }

  *out_found = (has_client_id && has_client_secret);
  return ESP_OK;
}
