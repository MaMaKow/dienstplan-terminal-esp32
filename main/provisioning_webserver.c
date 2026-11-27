/*
 * SPDX-FileCopyrightText: 2010-2022 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: CC0-1.0
 * https://github.com/FBEZ-docs-and-templates/devrel-tutorials-code/blob/main/tutorial-http-server/main/basic_http_server.c
 *     Das hier ist eine reine Kopie des Beispiels von Espressiv. Es muss
 * zunächst massiv angepasst werden.
 */

#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "sdkconfig.h"
#include <stdio.h>

static const char *TAG = "Provisioning Webserver";
static httpd_handle_t s_server = NULL;

/* An HTTP GET handler */
static esp_err_t hello_get_handler(httpd_req_t *req) {
  const char *resp_str = "<h1>Hello World</h1>";
  httpd_resp_send(req, resp_str, HTTPD_RESP_USE_STRLEN);
  return ESP_OK;
}

static const httpd_uri_t hello_world_uri = {.uri = "/",
                                            .method = HTTP_GET,
                                            .handler = hello_get_handler,
                                            .user_ctx = NULL};

esp_err_t provisioning_webserver_start() {
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  // config.lru_purge_enable = true;

  if (httpd_start(&s_server, &config) == ESP_OK) {
    ESP_LOGI(TAG, "Server ok, registering the URI handlers...");
    httpd_register_uri_handler(s_server, &hello_world_uri);
    // To add additional route:
    // httpd_register_uri_handler(server, &handler_function);
    return ESP_OK;
  }
  ESP_LOGI(TAG, "Error starting server");
  return ESP_ERR_HTTPD_TASK;
}
esp_err_t provisioning_webserver_stop() { return httpd_stop(s_server); }
