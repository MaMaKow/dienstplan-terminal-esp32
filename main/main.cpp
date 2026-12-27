#include "display_framebuffer.h"
#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_wifi_types_generic.h"
#include "fonts.h"
#include "freertos/FreeRTOS.h"
#include "freertos/projdefs.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "app_state_machine.h"
#include "buzzer.h"
#include "epaper_manager.h"
#include "http_manager.h"
#include "nfc_reader.h"
#include "nvs_config.h"
#include "portmacro.h"
#include "provisioning_webserver.h"
#include "secrets.h"
#include "soc/gpio_num.h"
#include "softap_config.h"
#include "time_manager.h"
#include "wifi_manager.h"

static const char *TAG = "DIENSTPLAN_TERMINAL_MAIN";
static TaskHandle_t s_provisioning_cleanup_task = NULL;
static esp_timer_handle_t s_state_timeout = NULL;

static void provisioning_cleanup_task(void *arg) {
  (void)arg;
  while (true) {

    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    provisioning_webserver_stop();
    ESP_LOGI(TAG, "Bitte nicht wundern, esp_wifi_set_mode(WIFI_MODE_STA) ruft "
                  "intern esp_wifi_stop(). Es folgt gleich ein "
                  "WIFI_EVENT_STA_DISCONNECTED.");
    esp_err_t sta_err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (ESP_OK != sta_err) {
      ESP_LOGE(TAG, "esp_wifi_set_mode: %s", esp_err_to_name(sta_err));
    }
  }
}

static void buzzer_task(void *pvParameters) {
  (void)pvParameters;
  while (true) {
    buzzer_update();
    // FREERTOS_HZ=100: pdMS_TO_TICKS(5) == 0, sonst Busy-Loop auf CPU1
    TickType_t delay = pdMS_TO_TICKS(10);
    vTaskDelay(delay > 0 ? delay : 1);
  }
}
static void on_registration(const http_response_t *response, void *ctx) {
  (void)ctx;
  app_event_t registration_event;
  if (response->err != ESP_OK) {
    ESP_LOGE(TAG, "Geräteregistrierung fehlgeschlagen: %s",
             esp_err_to_name(response->err));
    registration_event.type = APP_EVENT_REGISTRATION_REJECTED;
    app_state_machine_post_event(&registration_event);
    return;
  }
  if (response->status != 201) {
    ESP_LOGE(TAG, "Geräteregistrierung abgelehnt: HTTP %d", response->status);
    registration_event.type = APP_EVENT_REGISTRATION_REJECTED;
    app_state_machine_post_event(&registration_event);
    return;
  }
  // Die Antwort enthält ein Claim-Token und darf nicht protokolliert werden.
  ESP_LOGI(TAG, "Geräteregistrierung angelegt; Freigabe steht aus");
  registration_event.type = APP_EVENT_REGISTRATION_REQUEST_SENT;
  app_state_machine_post_event(&registration_event);
}

static void button_task(void *pvParameters) {
  bool last_stable = true; // nicht gedrückt
  while (true) {
    bool raw = (gpio_get_level(GPIO_NUM_33) == 0); // active-low
    if (raw != last_stable) {
      vTaskDelay(pdMS_TO_TICKS(20)); // Prellzeit abwarten
      if ((gpio_get_level(GPIO_NUM_33) == 0) == raw) {
        last_stable = raw;
        if (raw) {
          // Hier kommen später die Buchungsaktionen hin.
          /**
           * Authentifizierung: HTTP Basic mit `client_id:client_secret`;
           * ausschließlich über HTTPS.
          http_request_t request = {
              .path = "/v1/device-auth/token/",
              .method = HTTP_METHOD_POST,
              .post_body = "grant_type=client_credentials&scope=terminal",
              .cb = on_token,
          };
           */
        }
      }
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

static void ui_display_task(void *pvParameters) {
  (void)pvParameters;
  nfc_event_t event;
  char uid_text[9];
  esp_err_t last_wait_error = ESP_OK;
  app_state_t last_drawn_state = (app_state_t)-1;

  ESP_LOGI(TAG, "UI-Anzeige-Task gestartet; wartet auf NFC-Ereignisse");

  while (true) {
    app_state_t state = app_state_machine_get_state();

    if (APP_STATE_WARTE_AUF_WIFI_CONFIG == state) {
      if (last_drawn_state != APP_STATE_WARTE_AUF_WIFI_CONFIG) {
        char ap_ssid[SOFTAP_SSID_BUF_SIZE] = {0};
        char ap_pass[SOFTAP_PASSPHRASE_BUF_SIZE] = {0};
        esp_err_t err = softap_config_get_credentials(ap_ssid, sizeof(ap_ssid),
                                                      ap_pass, sizeof(ap_pass));
        if (err == ESP_OK) {
          epd_lock();
          epd_clear(EPD_WHITE);
          epd_draw_string(4, 8, "WLAN SSID:", &Font12, EPD_BLACK);
          epd_draw_string(4, 22, ap_ssid, &Font16, EPD_BLACK);
          epd_draw_string(4, 40, "WLAN Passphrase:", &Font12, EPD_BLACK);
          epd_draw_string(4, 54, ap_pass, &Font48, EPD_BLACK);
          epd_display();
          epd_unlock();
          last_drawn_state = APP_STATE_WARTE_AUF_WIFI_CONFIG;
        }
      }
      vTaskDelay(pdMS_TO_TICKS(200));
      continue;
    }
    if (APP_STATE_BEREIT_ZUR_REGISTRIERUNG == state) {
      if (last_drawn_state != APP_STATE_BEREIT_ZUR_REGISTRIERUNG) {
        epd_lock();
        epd_clear(EPD_WHITE);
        epd_draw_string(4, 8, "Mit Server verbunden", &Font12, EPD_BLACK);
        epd_draw_string(4, 40, "Registrierung läuft …", &Font16, EPD_BLACK);
        epd_display();
        epd_unlock();
        last_drawn_state = APP_STATE_BEREIT_ZUR_REGISTRIERUNG;
      }
      vTaskDelay(pdMS_TO_TICKS(200));
      continue;
    }
    if (APP_STATE_REGISTRIERUNG_LAEUFT == state) {
      if (last_drawn_state != APP_STATE_REGISTRIERUNG_LAEUFT) {
        epd_lock();
        epd_clear(EPD_WHITE);
        epd_draw_string(4, 8, "Registrierung", &Font12, EPD_BLACK);
        epd_draw_string(4, 40, "Anfrage läuft …", &Font16, EPD_BLACK);
        epd_display();
        epd_unlock();
        last_drawn_state = APP_STATE_REGISTRIERUNG_LAEUFT;
      }
      vTaskDelay(pdMS_TO_TICKS(200));
      continue;
    }
    if (APP_STATE_REGISTRIERUNG_FREIGABE_AUSSTEHEND == state) {
      if (APP_STATE_REGISTRIERUNG_FREIGABE_AUSSTEHEND != last_drawn_state) {
        epd_lock();
        epd_clear(EPD_WHITE);
        epd_draw_string(4, 8, "Registrierung", &Font12, EPD_BLACK);
        epd_draw_string(4, 40, "Bitte Registrierung", &Font16, EPD_BLACK);
        epd_draw_string(4, 60, "am Server bestätigen.", &Font16, EPD_BLACK);
        epd_display();
        epd_unlock();
        last_drawn_state = APP_STATE_REGISTRIERUNG_FREIGABE_AUSSTEHEND;
      }
      vTaskDelay(pdMS_TO_TICKS(200));
      continue;
    }
    if (APP_STATE_IDLE == state) {
      esp_err_t err = nfc_reader_wait_for_uid(&event, pdMS_TO_TICKS(500));
      if (err == ESP_OK) {
        last_wait_error = ESP_OK;
        snprintf(uid_text, sizeof(uid_text), "%02X%02X%02X%02X", event.uid[0],
                 event.uid[1], event.uid[2], event.uid[3]);
        epd_lock();
        epd_clear(EPD_WHITE);
        epd_draw_string(10, 8, "NFC Lesetest", &Font16, EPD_BLACK);
        epd_draw_string(10, 50, "UID:", &Font12, EPD_BLACK);
        epd_draw_string(10, 72, uid_text, &Font24, EPD_BLACK);
        epd_display();
        epd_unlock();
        last_drawn_state = APP_STATE_IDLE;
      } else if (err == ESP_ERR_TIMEOUT) {
        continue;
      } else {
        if (err != last_wait_error) {
          ESP_LOGE(TAG, "Warten auf NFC-UID fehlgeschlagen: %s",
                   esp_err_to_name(err));
          last_wait_error = err;
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
      }
      continue;
    }

    last_drawn_state = state;
    vTaskDelay(pdMS_TO_TICKS(200));
  }
}

static void on_timeout(void *arg) {
  (void)arg;
  app_event_t event = {.type = APP_EVENT_TIMEOUT};
  app_state_machine_post_event(&event);
}

// TODO: Erwägung, stets überprüfen, ob eine Queue + eigener Task sinnvoller
// wäre!
static void on_state_change(app_state_t previous_state,
                            app_state_t next_state) {
  if (APP_STATE_KARTE_GELESEN == next_state ||
      APP_STATE_BUCHUNG_AKTION_AUSWAEHLEN == next_state) {
    esp_timer_stop(s_state_timeout);
    esp_timer_start_once(s_state_timeout, 10 * 1000 * 1000); // 10 Sekunden
  } else if (APP_STATE_BUCHUNG_ERFOLGREICH == next_state ||
             APP_STATE_BUCHUNG_ABGELEHNT == next_state) {
    esp_timer_stop(s_state_timeout);
    esp_timer_start_once(s_state_timeout, 3 * 1000 * 1000); // 3 Sekunden
  } else {
    esp_timer_stop(s_state_timeout);
  }
  // (void)previous_state;
  if (APP_STATE_WLAN_VERBINDEN == next_state) {
    esp_err_t connect_err = wifi_manager_connect();
    if (ESP_OK != connect_err) {
      ESP_LOGE(TAG, "wifi_manager_connect: %s", esp_err_to_name(connect_err));
    }
  }
  if (APP_STATE_SOFTAP_EINRICHTUNG == previous_state &&
      APP_STATE_WARTE_AUF_WIFI_CONFIG == next_state) {
    // nichts – SoftAP muss offen bleiben
  }
  if (APP_STATE_BEREIT_ZUR_REGISTRIERUNG == next_state) {
    char security_code[7]; // sechs Ziffern plus Nullterminator
    for (int i = 0; i < 6; i++) {
      security_code[i] = '0' + (esp_random() % 10);
    }
    security_code[6] = '\0';

    // Request-Struktur initialisieren
    http_request_t request = {
        .path = "/v1/device-registrations",
        .method = HTTP_METHOD_POST,
        .content_type = "application/json",
        .post_body = "",
        .cb = on_registration,
        .cb_ctx = NULL,
    };
    uint8_t mac[6];
    esp_wifi_get_mac(WIFI_IF_STA, mac);
    snprintf(request.post_body, sizeof(request.post_body),
             "{\"device_name\":\"Dienstplan-Terminal-%02X%02X%02X\","
             "\"security_code\":\"%s\"}",
             mac[3], mac[4], mac[5], security_code);
    esp_err_t err = http_manager_enqueue(&request, pdMS_TO_TICKS(5000));
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Enqueue fehlgeschlagen: %s", esp_err_to_name(err));
      app_event_t registration_failed_event = {
          .type = APP_EVENT_REGISTRATION_REJECTED};
      app_state_machine_post_event(&registration_failed_event);
      buzzer_play(BUZZER_SOUND_FAILURE);
    } else {

      app_event_t registration_started_event = {
          .type = APP_EVENT_REGISTRATION_STARTED};
      app_state_machine_post_event(&registration_started_event);
    }
  }
  if (APP_STATE_IDLE == next_state) {
    // Wenn alles fertig ist, wird der Provisioning Webserver geschlossen.
    if (NULL != s_provisioning_cleanup_task) {
      xTaskNotifyGive(
          s_provisioning_cleanup_task); // nur wecken, nicht ausführen
    }
  }
}
/* ============================= */
/*           MAIN                */
/* ============================= */

extern "C" void app_main(void) {
  ESP_LOGI(TAG, "App gestartet!");
  esp_log_level_set("wifi", ESP_LOG_DEBUG);
  esp_log_level_set("esp_netif_lwip", ESP_LOG_DEBUG);
  esp_log_level_set("dhcpc", ESP_LOG_DEBUG);
  esp_log_level_set("spi_master", ESP_LOG_WARN);
  app_state_machine_start(); // muss vor wifi_init() laufen
  esp_timer_create_args_t timer_args = {
      .callback = &on_timeout,
      .arg = NULL,
      .dispatch_method = ESP_TIMER_TASK,
      .name = "state_timeout",
      .skip_unhandled_events = false,
  };
  ESP_ERROR_CHECK(esp_timer_create(&timer_args, &s_state_timeout));
  app_state_machine_set_callback(on_state_change);
  ESP_ERROR_CHECK(nvs_config_init());
  extern const char dev_ca_pem_start[] asm("_binary_dev_ca_pem_start");
  extern const char dev_ca_pem_end[] asm("_binary_dev_ca_pem_end");
  ESP_LOGI(TAG, "Embedded CA length=%d",
           (int)(dev_ca_pem_end - dev_ca_pem_start));
  ESP_LOGI(TAG, "Embedded CA head: %.80s", dev_ca_pem_start);
  gpio_config_t io_conf = {
      .pin_bit_mask = (1ULL << GPIO_NUM_33),
      .mode = GPIO_MODE_INPUT,
      .pull_up_en = GPIO_PULLUP_ENABLE,
      .pull_down_en = GPIO_PULLDOWN_DISABLE,
      .intr_type = GPIO_INTR_DISABLE,
  };
  ESP_ERROR_CHECK(gpio_config(&io_conf));
  app_event_t event_startup_complete = {
      .type = APP_EVENT_STARTUP_COMPLETE,
  };

  BaseType_t created =
      xTaskCreate(provisioning_cleanup_task, "provisioning_cleanup", 4096, NULL,
                  3, &s_provisioning_cleanup_task);
  if (pdPASS != created) {
    ESP_LOGE(TAG, "Cleanup Task konnte nicht gestartet werden.");
  }
  esp_err_t err = app_state_machine_post_event(&event_startup_complete);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Failed to post APP_EVENT_STARTUP_COMPLETE event: %s",
             esp_err_to_name(err));
  }
  wifi_init(); // Muss vor provisioning_webserver_start() laufen.

  ESP_ERROR_CHECK(http_manager_start());
  if (app_state_machine_is_pre_connection_phase()) {
    ESP_ERROR_CHECK(
        provisioning_webserver_start()); // Muss nach esp_wifi_start() mit
                                         // aktivem AP-Modus laufen
  }

  ESP_LOGI(TAG, "Buzzer init:");
  buzzer_init(GPIO_NUM_25);
  ESP_LOGI(TAG, "Create buzzer task:");
  xTaskCreate(buzzer_task, "buzzer", 4096, NULL, 4, NULL);
  xTaskCreate(button_task, "button", 4096, NULL, 4, NULL);
  epd_init();
  // Zeitzone setzen (Deutschland)
  setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
  tzset();
  epd_lock();
  epd_draw_string(0, 0, "NFC Terminal Dienstplan", &Font12, EPD_BLACK);
  epd_unlock();
  {
    esp_err_t nfc_err = nfc_reader_start();
    if (nfc_err != ESP_OK) {
      ESP_LOGE(TAG, "NFC-Start fehlgeschlagen: %s", esp_err_to_name(nfc_err));
    }
  }
  xTaskCreate(time_task, "time_task", 4096, NULL, 5, NULL);

  BaseType_t ui_task_created =
      xTaskCreate(ui_display_task, "ui_display", 4096, NULL, 3, NULL);
  if (ui_task_created != pdPASS) {
    ESP_LOGE(TAG, "UI-Anzeige-Task konnte nicht gestartet werden");
  }
}
