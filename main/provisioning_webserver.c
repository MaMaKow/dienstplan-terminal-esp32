#include "dns_redirect.h"
#include "esp_err.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "sdkconfig.h"
#include <stdio.h>
#include <string.h>

static const char *TAG = "Provisioning Webserver";
static httpd_handle_t s_server = NULL;
extern const uint8_t portal_html_gz_start[] asm("_binary_portal_html_gz_start");
extern const uint8_t portal_html_gz_end[] asm("_binary_portal_html_gz_end");
static char s_portal_url[32] = {
    0}; // "http://255.255.255.255/" = 23 Zeichen + NUL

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
