#include "http_manager.h"
#include "esp_err.h"
#include "http_config.h" // Wird erst durch tools/mock-server/start.sh geschrieben @TODO Später durch echte Konfiguration ersetzen!
#include "lwip/inet.h"   // inet_ntoa_r, ip4_addr_t
#include "lwip/netdb.h"  // getaddrinfo, freeaddrinfo, struct addrinfo
#include "lwip/sockets.h" // struct sockaddr_in, sockaddr_storage
#include "nvs_config.h"

#include <stddef.h>
#include <string.h>
#include <sys/param.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#define HTTP_QUEUE_LEN 8
#define HTTP_TASK_STACK 8192 // TLS (mbedTLS) braucht deutlich mehr als 4096

static const char *TAG = "HTTP_MANAGER";

extern const char dev_ca_pem_start[] asm("_binary_dev_ca_pem_start");

static QueueHandle_t s_queue;
static esp_http_client_handle_t s_client;
static http_response_t
    s_response; // nur vom http_task benutzt -> kein Mutex nötig

/* Sammelt den Response-Body in s_resp (über config.user_data). */
static esp_err_t http_event_handler(esp_http_client_event_t *evt) {
  http_response_t *response = (http_response_t *)evt->user_data;
  if (evt->event_id == HTTP_EVENT_ON_DATA && response != NULL) {
    size_t space =
        sizeof(response->body) - 1 - response->body_len; // 1 Byte für '\0'
    size_t n = MIN((size_t)evt->data_len, space);
    if (n > 0) {
      memcpy(response->body + response->body_len, evt->data, n);
      response->body_len += n;
      response->body[response->body_len] = '\0';
    }
  }
  return ESP_OK;
}

static void http_task(void *arg) {
  (void)arg;
  http_request_t request;
  static char s_base_url[NVS_CFG_SERVER_URL_MAX_LEN + 1];
  s_base_url[0] = '\0';
  char full_url[NVS_CFG_SERVER_URL_MAX_LEN +
                sizeof(((http_request_t *)0)->path) + 2];

  while (true) {
    // Blockiert, bis ein Eintrag da ist: keine CPU-Last, kein Polling.
    if (xQueueReceive(s_queue, &request, portMAX_DELAY) != pdTRUE) {
      continue;
    }

    memset(&s_response, 0, sizeof(s_response));

    // Beginnt die URL mit '/', wird nur der Pfad ersetzt; Host, Port und TLS
    // bleiben aus der Config von http_manager_start().
    if ('\0' == s_base_url[0]) {
      bool out_found;
      esp_err_t nvs_err = nvs_config_load_server_url(
          s_base_url, NVS_CFG_SERVER_URL_MAX_LEN, &out_found);
      if (ESP_OK != nvs_err || true != out_found) {
        ESP_LOGE(TAG, "Server-URL nicht verfügbar: %s",
                 esp_err_to_name(nvs_err));
        s_response.err = ESP_ERR_NOT_FOUND;
        s_response.status = 0;
        s_response.body_len = 0;
        if (NULL != request.cb) {
          request.cb(&s_response, request.cb_ctx);
        }
        continue;
      }
    }

    const char *path =
        (request.path[0] == '/') ? request.path + 1 : request.path;
    size_t base_len = strlen(s_base_url);
    size_t path_len = strlen(path);
    if (base_len + path_len + 1 > sizeof(full_url)) {
      ESP_LOGE(TAG, "URL zu lang (%u + %u Bytes)", (unsigned)base_len,
               (unsigned)path_len);
      s_response.err = ESP_ERR_INVALID_SIZE;
      if (NULL != request.cb) {
        request.cb(&s_response, request.cb_ctx);
      }
      continue;
    }

    memcpy(full_url, s_base_url, base_len);
    memcpy(full_url + base_len, path, path_len + 1); // inkl. '\0'

    esp_http_client_set_url(s_client, full_url);
    esp_http_client_set_method(s_client, request.method);
    if (request.post_body[0] != '\0') {
      const char *content_type = request.content_type[0] != '\0'
                                     ? request.content_type
                                     : "application/json";
      esp_http_client_set_header(s_client, "Content-Type", content_type);
      esp_http_client_set_post_field(s_client, request.post_body,
                                     strlen(request.post_body));
    } else {
      esp_http_client_set_post_field(s_client, NULL, 0);
    }

    s_response.err = esp_http_client_perform(s_client);
    if (s_response.err == ESP_OK) {
      s_response.status = esp_http_client_get_status_code(s_client);
      ESP_LOGI(TAG, "%s -> HTTP %d (%u Bytes)", request.path, s_response.status,
               (unsigned)s_response.body_len);
    } else {
      ESP_LOGE(TAG, "%s fehlgeschlagen: %s", request.path,
               esp_err_to_name(s_response.err));
    }

    // Läuft im http_task: kurz halten, nichts Langsames (z.B. E-Paper) direkt
    // hier machen, sondern ein Event/eine Queue an den UI-Task schicken.
    if (request.cb != NULL) {
      request.cb(&s_response, request.cb_ctx);
    }
  }
}

esp_err_t http_manager_start(void) {
  if (s_queue != NULL) {
    return ESP_ERR_INVALID_STATE;
  }

  s_queue = xQueueCreate(HTTP_QUEUE_LEN, sizeof(http_request_t));
  if (s_queue == NULL) {
    return ESP_ERR_NO_MEM;
  }

  esp_http_client_config_t config = {
      .host = HTTP_SERVER_HOST,
      .port = HTTP_SERVER_PORT,
      .path = "/",
      .transport_type = HTTP_TRANSPORT_OVER_SSL,
      .event_handler = http_event_handler,
      .user_data = &s_response,
      .cert_pem = dev_ca_pem_start,
      .timeout_ms = 5000,
  };
  s_client = esp_http_client_init(&config);
  if (s_client == NULL) {
    vQueueDelete(s_queue);
    s_queue = NULL;
    return ESP_FAIL;
  }

  if (xTaskCreate(http_task, "http", HTTP_TASK_STACK, NULL, 3, NULL) !=
      pdPASS) {
    esp_http_client_cleanup(s_client);
    vQueueDelete(s_queue);
    s_client = NULL;
    s_queue = NULL;
    return ESP_ERR_NO_MEM;
  }
  return ESP_OK;
}

esp_err_t http_manager_enqueue(const http_request_t *req, TickType_t timeout) {
  if (s_queue == NULL || req == NULL) {
    return ESP_ERR_INVALID_STATE;
  }
  // xQueueSend kopiert sizeof(http_request_t) Bytes in die Queue.
  return xQueueSend(s_queue, req, timeout) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}
