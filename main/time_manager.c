#include "time_manager.h"
#include "app_state_machine.h"
#include "epaper_manager.h"
#include "esp_log.h"
#include "esp_sntp.h"
#include "fonts.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "wifi_manager.h"
#include <stdbool.h>
#include <time.h>

/* ============================= */
/*            NTP                */
/* ============================= */
static const char *TAG = "TIME_NTP";
static bool s_ntp_is_started = false;
static volatile bool s_time_valid = false;

static void on_time_sync(struct timeval *tv) {
  s_time_valid = true;
  ESP_LOGI(TAG, "NTP-Sync: %lld", (long long)tv->tv_sec);
}

static void ntp_init(void) {
  if (true == s_ntp_is_started) {
    return;
  }
  ESP_LOGI(TAG, "Starte NTP...");
  esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
  esp_sntp_setservername(0, "de.pool.ntp.org");
  esp_sntp_set_time_sync_notification_cb(on_time_sync);
  esp_sntp_init();
  s_ntp_is_started = true;
}

/* ============================= */
/*           TIME TASK           */
/* ============================= */

void time_task(void *pvParameters) {
  const TickType_t update_period = pdMS_TO_TICKS(60 * 1000);

  while (1) {
    if (false == s_ntp_is_started && wifi_is_connected()) {
      ntp_init();
    }
    if (app_state_machine_get_state() != APP_STATE_IDLE) {
      // Nicht-IDLE: yielden, damit IDLE1 den WDT füttern kann
      vTaskDelay(pdMS_TO_TICKS(1000));
      continue;
    }
    if (!s_time_valid) {
      // Noch keine Zeit vom NTP empfangen
      vTaskDelay(pdMS_TO_TICKS(1000)); // 1 s warten, dann neu prüfen
      continue;
    }
    time_t now;
    struct tm timeinfo;

    time(&now);
    localtime_r(&now, &timeinfo);

    char strftime_buf[64];
    strftime(strftime_buf, sizeof(strftime_buf), "%d.%m.%Y %H:%M:%S",
             &timeinfo);
    char date_buf[64];
    strftime(date_buf, sizeof(date_buf), "%d.%m.%Y", &timeinfo);
    char time_buf[64];
    strftime(time_buf, sizeof(time_buf), "%H:%M", &timeinfo);

    ESP_LOGD(TAG, "Aktuelle Zeit: %s", strftime_buf);
    epd_lock();
    // erneut prüfen, falls der State zwischen Check und Lock gewechselt ist
    if (app_state_machine_get_state() == APP_STATE_IDLE) {
      epd_draw_string(EPD_TIME_X, EPD_TIME_Y, time_buf, &EPD_TIME_FONT,
                      EPD_BLACK);
      epd_draw_string(10, 90, date_buf, &Font16, EPD_BLACK);
      epd_display();
    }
    epd_unlock();

    // 60 s bis zum nächsten Render. Die Periode ist Render-Zeit + 60 s;
    // das ist für eine Uhr-Anzeige vernachlässigbar, weil die angezeigte
    // Zeit aus der Systemuhr (NTP) kommt, nicht aus der Loop-Frequenz.
    vTaskDelay(update_period);
  }
}
