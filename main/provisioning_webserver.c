#include "app_state_machine.h"
#include "cJSON.h"
#include "dns_redirect.h"
#include "esp_err.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "http_parser.h"
#include "nvs_config.h"
#include "sdkconfig.h"
#include "wifi_manager.h"
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  char ssid[NVS_CFG_WIFI_SSID_MAX_LEN + 1];
  char passphrase[NVS_CFG_WIFI_PASSWORD_MAX_LEN + 1];
} wifi_credentials_t;

static const char *TAG = "Provisioning Webserver";
static httpd_handle_t s_server = NULL;
extern const uint8_t portal_html_gz_start[] asm("_binary_portal_html_gz_start");
extern const uint8_t portal_html_gz_end[] asm("_binary_portal_html_gz_end");
static char s_portal_url[32] = {
    0}; // "http://255.255.255.255/" = 23 Zeichen + NUL

static esp_err_t save_and_apply_server_url(const char *server_url) {
  esp_err_t err = nvs_config_save_server_url(server_url);
  return err;
}

static esp_err_t save_and_apply_credentials(const wifi_credentials_t *cred) {
  // NVS-API nimmt Strings – kein Struct nötig
  esp_err_t err = nvs_config_save_wifi_sta(cred->ssid, cred->passphrase);
  if (ESP_OK != err) {
    return err;
  }
  app_event_t app_event_wifi_credentials_received = {
      .type = APP_EVENT_WIFI_CREDENTIALS_RECEIVED};
  esp_err_t post_event_err =
      app_state_machine_post_event(&app_event_wifi_credentials_received);
  if (ESP_OK != post_event_err) {
    ESP_LOGW(TAG, "State machine lehnt Credentials ab: %s",
             esp_err_to_name(post_event_err));
    return post_event_err;
  }
  return ESP_OK;
  //@TODO Die State machine wurde über den Wechsel informiert.
  // STA-Verbindung über task naus der main.cpp anstoßen (wifi_manager)
}
static esp_err_t check_ssid(const cJSON *json_ssid) {
  if (!cJSON_IsString(json_ssid)) {
    return ESP_FAIL;
  }
  if (!json_ssid->valuestring) {
    return ESP_FAIL;
  }
  if (strlen(json_ssid->valuestring) < 1) {
    return ESP_FAIL;
  }
  if (strlen(json_ssid->valuestring) > 32) {
    return ESP_FAIL;
  }
  return ESP_OK;
}
static esp_err_t check_passphrase(const cJSON *json_passphrase) {
  if (!cJSON_IsString(json_passphrase)) {
    return ESP_FAIL;
  }
  if (!json_passphrase->valuestring) {
    return ESP_FAIL;
  }
  if (strlen(json_passphrase->valuestring) < 8) {
    return ESP_FAIL;
  }
  if (strlen(json_passphrase->valuestring) > 64) {
    return ESP_FAIL;
  }
  return ESP_OK;
}

static esp_err_t check_server_url(const cJSON *json_server_url) {
  if (!cJSON_IsString(json_server_url)) {
    return ESP_FAIL;
  }
  if (!json_server_url->valuestring) {
    return ESP_FAIL;
  }
  if (strlen(json_server_url->valuestring) < 9) {
    return ESP_FAIL;
  }
  if (strlen(json_server_url->valuestring) > NVS_CFG_SERVER_URL_MAX_LEN) {
    return ESP_FAIL;
  }
  if (strncmp(json_server_url->valuestring, "https://", 8) != 0) {
    return ESP_FAIL;
  }
  return ESP_OK;
}

static esp_err_t save_post_handler(httpd_req_t *request) {
  // 1) Content-Type prüfen, muss application/json sein.
  char content_type[32] = {0};
  if (httpd_req_get_hdr_value_str(request, "Content-Type", content_type,
                                  sizeof(content_type)) == ESP_OK) {
    if (strncmp(content_type, "application/json", 16) != 0) {
      return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                 "JSON erwartet");
    };
  } else {
    return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                               "Content-Type konnte nicht gelesen werden.");
  }

  // 2) Größe begrenzen (Schutz gegen Missbrauch)
  const size_t max_body = 512;
  if (request->content_len == 0 || request->content_len > max_body) {
    return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                               "Body-Größe ungültig");
  }

  // 3) Body vollständig gelesen
  // httpd_req_recv kann weniger Bytes liefern als angefordert, daher muss in
  // einer Schleife gelesen werden, bis content_len erreicht ist.
  char *body = malloc(request->content_len + 1);
  if (!body) {
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "Out Of Memory");
  }
  size_t received_bytes = 0;
  int timeout_count = 0;
  const int MAX_TIMEOUTS = 2; // Entspricht der Kommentar-Absicht

  while (received_bytes < request->content_len) {
    int bytes_read = httpd_req_recv(request, body + received_bytes,
                                    request->content_len - received_bytes);
    if (bytes_read == HTTPD_SOCK_ERR_TIMEOUT) {
      if (++timeout_count > MAX_TIMEOUTS) {
        free(body);
        return httpd_resp_send_err(request, HTTPD_408_REQ_TIMEOUT,
                                   "Zu viele Timeouts");
      }
      continue;
    }
    if (bytes_read <= 0) {
      free(body);
      return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                 "Body unvollständig");
    }
    timeout_count = 0; // Für nächten Durchlauf der While SChleife zurücksetzen
    received_bytes += bytes_read;
  }
  body[received_bytes] = '\0';

  // 4) JSON parsen
  char server_url[NVS_CFG_SERVER_URL_MAX_LEN + 1];
  wifi_credentials_t credentials = {0};
  cJSON *json_body = cJSON_Parse(body);
  free(body);
  if (!json_body) {
    return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "JSON ungültig");
  }

  const cJSON *json_ssid = cJSON_GetObjectItemCaseSensitive(json_body, "ssid");
  const cJSON *json_server_url =
      cJSON_GetObjectItemCaseSensitive(json_body, "server_url");
  const cJSON *json_passphrase =
      cJSON_GetObjectItemCaseSensitive(json_body, "passphrase");
  esp_err_t result_ssid = check_ssid(json_ssid);
  esp_err_t result_passphrase = check_passphrase(json_passphrase);
  esp_err_t result_server_url = check_server_url(json_server_url);
  bool url_ok = (ESP_OK == result_server_url);
  bool wifi_ok = (ESP_OK == result_ssid && ESP_OK == result_passphrase);
  if (!url_ok || !wifi_ok) {
    cJSON_Delete(json_body);
    return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                               "SSID/Passphrase/Server-URL ungueltig");
  }
  strlcpy(server_url, json_server_url->valuestring, sizeof(server_url));

  strlcpy(credentials.ssid, json_ssid->valuestring, sizeof(credentials.ssid));
  strlcpy(credentials.passphrase, json_passphrase->valuestring,
          sizeof(credentials.passphrase));
  // Sicherstellen, dass die Server URL immer mit / endet:
  size_t server_url_len = strlen(server_url);
  if (server_url_len > 0 && (server_url[server_url_len - 1]) != '/') {
    if (server_url_len >= sizeof(server_url) - 1) {
      // URL ist zu lang um den benötigten slash am Ende anzufügen.
      cJSON_Delete(json_body);
      return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                 "Server-URL ist zu lang.");
    }
    server_url[server_url_len] = '/';
    server_url[server_url_len + 1] = '\0';
  }
  if (ESP_OK != save_and_apply_server_url(server_url)) {
    cJSON_Delete(json_body);
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "Server-URL speichern fehlgeschlagen");
  }

  if (ESP_OK != save_and_apply_credentials(&credentials)) {
    cJSON_Delete(json_body);
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "Credentials speichern fehlgeschlagen");
  }
  cJSON_Delete(json_body); // The whole object and all of its components have to
                           // be deleted.

  // 6) Erfolg an den Browser melden:
  httpd_resp_set_type(request, "text/plain");
  return httpd_resp_send(request, "OK", HTTPD_RESP_USE_STRLEN);
}

/* An HTTP GET handler */
static esp_err_t serve_portal(httpd_req_t *req) {
  httpd_resp_set_type(req, "text/html");
  httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");

  const size_t size = portal_html_gz_end - portal_html_gz_start;
  return httpd_resp_send(req, (const char *)portal_html_gz_start, size);
}

static esp_err_t catch_all_handler(httpd_req_t *req) {
  char host[64] = {0};
  httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host));

  // Bekannte Portal-Probes: Portal direkt ausliefern, KEIN Redirect nötig,
  // KEINE Erfolgsantwort – iOS-Websheet zeigt das sofort an
  if (strstr(host, "apple.com") || strstr(host, "gstatic.com") ||
      strstr(host, "google.com") || strstr(host, "msftconnecttest.com") ||
      strstr(host, "msftncsi.com") || strstr(host, "firefox.com") ||
      strstr(host, "g.cr")) {
    return serve_portal(req);
  }
  // alles andere: aufs Portal umleiten
  httpd_resp_set_status(req, "302 Found");
  httpd_resp_set_hdr(req, "Location", s_portal_url);
  return httpd_resp_send(req, NULL, 0);
}

static const httpd_uri_t captiveportal_uri = {
    .uri = "/", .method = HTTP_GET, .handler = serve_portal, .user_ctx = NULL};
static const httpd_uri_t save_uri = {.uri = "/save",
                                     .method = HTTP_POST,
                                     .handler = save_post_handler,
                                     .user_ctx = NULL};

esp_err_t provisioning_webserver_start() {
  // get a handle to configure DHCP with
  esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
  if (netif == NULL) {
    ESP_LOGE(TAG, "WIFI_AP_DEF netif not found – SoftAP nicht gestartet?");
    httpd_stop(s_server);
    s_server = NULL;
    return ESP_ERR_INVALID_STATE;
  }
  esp_netif_ip_info_t ip_info;
  if (esp_netif_get_ip_info(netif, &ip_info) != ESP_OK) {
    ESP_LOGE(TAG, "Konnte AP-IP nicht aus netif auslesen.");
    httpd_stop(s_server);
    s_server = NULL;
    return ESP_ERR_INVALID_STATE;
  }

  // URL einmalig bauen – IP2STR liefert die Oktette aus ip_info.ip.addr
  snprintf(s_portal_url, sizeof(s_portal_url), "http://" IPSTR "/",
           IP2STR(&ip_info.ip));
  ESP_LOGI(TAG, "Captive-Portal-URL: %s", s_portal_url);
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.max_open_sockets = 4;    // nur ein Smartphone erwartet -> RAM sparen
  config.lru_purge_enable = true; // älteste Verbindung recyceln statt ablehnen
  config.uri_match_fn =
      httpd_uri_match_wildcard; // nötig für Catch-All für Captive Portal

  if (httpd_start(&s_server, &config) == ESP_OK) {
    ESP_LOGI(TAG, "Server ok, registering the URI handlers...");
    httpd_register_uri_handler(s_server, &captiveportal_uri);
    httpd_register_uri_handler(s_server, &save_uri);
    // To add additional route:
    // httpd_register_uri_handler(server, &handler_function);
    // Catch-All ALS LETZTES:
    static const httpd_uri_t catch_all = {
        .uri = "/*",
        .method = HTTP_GET,
        .handler = catch_all_handler,
    };
    httpd_register_uri_handler(s_server, &catch_all);

    // DHCP-Option 114 mit der dynamischen URL
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_netif_dhcps_stop(netif));
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_netif_dhcps_option(
        netif, ESP_NETIF_OP_SET, ESP_NETIF_CAPTIVEPORTAL_URI, s_portal_url,
        strlen(s_portal_url)));
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_netif_dhcps_start(netif));

    esp_err_t err = dns_server_start();
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "DNS-Server Start fehlgeschlagen: %s",
               esp_err_to_name(err));
      httpd_stop(s_server);
      s_server = NULL;
      return err;
    }
    return ESP_OK;
  }
  ESP_LOGI(TAG, "Error starting server");
  return ESP_ERR_HTTPD_TASK;
}

esp_err_t provisioning_webserver_stop() {
  dns_server_stop();
  if (s_server == NULL)
    return ESP_OK;
  esp_err_t stop_result = httpd_stop(s_server);
  s_server = NULL;
  return stop_result;
}
