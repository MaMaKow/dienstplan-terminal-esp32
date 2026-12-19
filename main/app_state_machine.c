#include "app_state_machine.h"

#include "esp_err.h"
#include "esp_log.h"
#include <stdbool.h>

static const char *TAG = "APP_SM";

static app_state_t current_state = APP_STATE_STARTUP;
static app_state_change_cb_t s_state_change_cb = NULL;

static const char *state_to_str(app_state_t state) {
  switch (state) {
  case APP_STATE_STARTUP:
    return "APP_STATE_STARTUP";
  case APP_STATE_SOFTAP_EINRICHTUNG:
    return "APP_STATE_SOFTAP_EINRICHTUNG";
  case APP_STATE_WARTE_AUF_WIFI_CONFIG:
    return "APP_STATE_WARTE_AUF_WIFI_CONFIG";
  case APP_STATE_WLAN_VERBINDEN:
    return "APP_STATE_WLAN_VERBINDEN";
  case APP_STATE_BEREIT_ZUR_REGISTRIERUNG:
    return "APP_STATE_BEREIT_ZUR_REGISTRIERUNG";
  case APP_STATE_REGISTRIERUNG_LAEUFT:
    return "APP_STATE_REGISTRIERUNG_LAEUFT";
  case APP_STATE_REGISTRIERUNG_FREIGABE_AUSSTEHEND:
    return "APP_STATE_REGISTRIERUNG_FREIGABE_AUSSTEHEND";
  case APP_STATE_CREDENTIALS_SPEICHERN:
    return "APP_STATE_CREDENTIALS_SPEICHERN";
  case APP_STATE_TOKEN_ABRUFEN:
    return "APP_STATE_TOKEN_ABRUFEN";
  case APP_STATE_IDLE:
    return "APP_STATE_IDLE";
  case APP_STATE_KARTE_GELESEN:
    return "APP_STATE_KARTE_GELESEN";
  case APP_STATE_BUCHUNG_MITARBEITER_ERMITTELN:
    return "APP_STATE_BUCHUNG_MITARBEITER_ERMITTELN";
  case APP_STATE_BUCHUNG_AKTION_AUSWAEHLEN:
    return "APP_STATE_BUCHUNG_AKTION_AUSWAEHLEN";
  case APP_STATE_BUCHUNG_LAEUFT:
    return "APP_STATE_BUCHUNG_LAEUFT";
  case APP_STATE_BUCHUNG_ERFOLGREICH:
    return "APP_STATE_BUCHUNG_ERFOLGREICH";
  case APP_STATE_BUCHUNG_ABGELEHNT:
    return "APP_STATE_BUCHUNG_ABGELEHNT";
  default:
    return "APP_STATE_UNBEKANNT";
  }
}

static const char *event_to_str(app_event_type_t type) {
  switch (type) {
  case APP_EVENT_STARTUP_COMPLETE:
    return "APP_EVENT_STARTUP_COMPLETE";
  case APP_EVENT_SOFT_AP_STARTED:
    return "APP_EVENT_SOFT_AP_STARTED";
  case APP_EVENT_WIFI_CREDENTIALS_RECEIVED:
    return "APP_EVENT_WIFI_CREDENTIALS_RECEIVED";
  case APP_EVENT_WIFI_CONNECTED:
    return "APP_EVENT_WIFI_CONNECTED";
  case APP_EVENT_WIFI_FAILED:
    return "APP_EVENT_WIFI_FAILED";
  case APP_EVENT_REGISTRATION_STARTED:
    return "APP_EVENT_REGISTRATION_STARTED";
  case APP_EVENT_REGISTRATION_REQUEST_SENT:
    return "APP_EVENT_REGISTRATION_REQUEST_SENT";
  case APP_EVENT_REGISTRATION_APPROVED:
    return "APP_EVENT_REGISTRATION_APPROVED";
  case APP_EVENT_REGISTRATION_REJECTED:
    return "APP_EVENT_REGISTRATION_REJECTED";
  case APP_EVENT_TOKEN_ACQUIRED:
    return "APP_EVENT_TOKEN_ACQUIRED";
  case APP_EVENT_AUTH_SUCCESS:
    return "APP_EVENT_AUTH_SUCCESS";
  case APP_EVENT_CREDENTIALS_SAVED:
    return "APP_EVENT_CREDENTIALS_SAVED";
  case APP_EVENT_TIMEOUT:
    return "APP_EVENT_TIMEOUT";
  case APP_EVENT_CARD_DETECTED:
    return "APP_EVENT_CARD_DETECTED";
  default:
    return "APP_EVENT_UNBEKANNT";
  }
}
static esp_err_t apply_transition(app_state_t next_state,
                                  app_event_type_t type) {
  app_state_t previous_state = current_state;
  if (previous_state == next_state) {
    return ESP_OK;
  }

  current_state = next_state;
  // Lokale Kopie anfertigen: falls der Callback selbst set_callback ruft oder
  // ein anderer Task den Zeiger während des Aufrufs ändert.
  ESP_LOGI(TAG, "Uebergang ERFOLGREICH: %s (%d) + %s (%d) -> %s (%d)",
           state_to_str(previous_state), (int)previous_state,
           event_to_str(type), (int)type, state_to_str(current_state),
           (int)current_state);
  app_state_change_cb_t callback = s_state_change_cb;
  if (NULL != callback) {
    callback(previous_state, next_state);
  }
  return ESP_OK;
}

static esp_err_t reject_transition(app_event_type_t type, const char *reason) {
  ESP_LOGW(
      TAG,
      "Uebergang ABGELEHNT (%s): aktueller State=%s (%d), Event=%s (%d) -> %s",
      reason, state_to_str(current_state), (int)current_state,
      event_to_str(type), (int)type, esp_err_to_name(ESP_ERR_INVALID_STATE));
  return ESP_ERR_INVALID_STATE;
}

esp_err_t app_state_machine_start(void) {
  //@TODO: Hier muss noch unterschieden werden, ob die Provisionierung bereits
  // abgeschlossen wurde.
  current_state = APP_STATE_STARTUP;
  ESP_LOGI(TAG, "State Machine gestartet; initialer State=%s (%d)",
           state_to_str(current_state), (int)current_state);
  return ESP_OK;
}

esp_err_t app_state_machine_post_event(const app_event_t *event) {
  if (event == NULL) {
    ESP_LOGE(TAG,
             "post_event fehlgeschlagen: event==NULL, aktueller State=%s (%d)",
             state_to_str(current_state), (int)current_state);
    return ESP_ERR_INVALID_ARG;
  }

  ESP_LOGI(TAG, "post_event aufgerufen: aktueller State=%s (%d), Event=%s (%d)",
           state_to_str(current_state), (int)current_state,
           event_to_str(event->type), (int)event->type);

  switch (current_state) {
    // CAVE! Jeder gueltige Uebergang endet mit return ESP_OK; ungueltige mit
    // reject_transition(...) / ESP_ERR_INVALID_STATE.

  case APP_STATE_STARTUP:
    if (event->type == APP_EVENT_STARTUP_COMPLETE) {
      return apply_transition(APP_STATE_SOFTAP_EINRICHTUNG, event->type);
    }
    return reject_transition(event->type,
                             "Event im State STARTUP nicht erlaubt");

  case APP_STATE_SOFTAP_EINRICHTUNG:
    if (event->type == APP_EVENT_SOFT_AP_STARTED) {
      return apply_transition(APP_STATE_WARTE_AUF_WIFI_CONFIG, event->type);
    }
    return reject_transition(event->type,
                             "Event im State SOFTAP_EINRICHTUNG nicht erlaubt");

  case APP_STATE_WARTE_AUF_WIFI_CONFIG:
    if (event->type == APP_EVENT_WIFI_CREDENTIALS_RECEIVED) {
      return apply_transition(APP_STATE_WLAN_VERBINDEN, event->type);
    }
    return reject_transition(
        event->type, "Event im State WARTE_AUF_WIFI_CONFIG nicht erlaubt");

  case APP_STATE_WLAN_VERBINDEN:
    if (event->type == APP_EVENT_WIFI_CONNECTED) {
      return apply_transition(APP_STATE_BEREIT_ZUR_REGISTRIERUNG, event->type);
    }
    if (event->type == APP_EVENT_WIFI_FAILED) {
      return apply_transition(APP_STATE_WARTE_AUF_WIFI_CONFIG, event->type);
    }
    return reject_transition(event->type,
                             "Event im State WLAN_VERBINDEN nicht erlaubt");

  case APP_STATE_BEREIT_ZUR_REGISTRIERUNG:
    if (event->type == APP_EVENT_REGISTRATION_STARTED) {
      return apply_transition(APP_STATE_REGISTRIERUNG_LAEUFT, event->type);
    }
    if (event->type == APP_EVENT_REGISTRATION_REJECTED) {
      return apply_transition(APP_STATE_WARTE_AUF_WIFI_CONFIG, event->type);
    }
    return reject_transition(
        event->type, "Event im State BEREIT_ZUR_REGISTRIERUNG nicht erlaubt");

  case APP_STATE_REGISTRIERUNG_LAEUFT:
    if (event->type == APP_EVENT_REGISTRATION_REQUEST_SENT) {
      return apply_transition(APP_STATE_REGISTRIERUNG_FREIGABE_AUSSTEHEND,
                              event->type);
    }
    if (event->type == APP_EVENT_REGISTRATION_REJECTED) {
      return apply_transition(APP_STATE_BEREIT_ZUR_REGISTRIERUNG, event->type);
    }
    return reject_transition(
        event->type, "Event im State REGISTRIERUNG_LAEUFT nicht erlaubt");

  case APP_STATE_REGISTRIERUNG_FREIGABE_AUSSTEHEND:
    if (event->type == APP_EVENT_REGISTRATION_APPROVED) {
      return apply_transition(APP_STATE_CREDENTIALS_SPEICHERN, event->type);
    }
    if (event->type == APP_EVENT_REGISTRATION_REJECTED) {
      return apply_transition(APP_STATE_BEREIT_ZUR_REGISTRIERUNG, event->type);
    }
    return reject_transition(
        event->type,
        "Event im State REGISTRIERUNG_FREIGABE_AUSSTEHEND nicht erlaubt");

  case APP_STATE_CREDENTIALS_SPEICHERN:
    if (event->type == APP_EVENT_CREDENTIALS_SAVED) {
      return apply_transition(APP_STATE_TOKEN_ABRUFEN, event->type);
    }
    return reject_transition(
        event->type, "Event im State CREDENTIALS_SPEICHERN nicht erlaubt");

  case APP_STATE_TOKEN_ABRUFEN:
    if (event->type == APP_EVENT_AUTH_SUCCESS) {
      return apply_transition(APP_STATE_IDLE, event->type);
    }
    return reject_transition(event->type,
                             "Event im State TOKEN_ABRUFEN nicht erlaubt");
  case APP_STATE_KARTE_GELESEN:
    if (event->type == APP_EVENT_TIMEOUT) {
      return apply_transition(APP_STATE_IDLE, event->type);
    }
    return reject_transition(
        event->type, "Event im State APP_STATE_KARTE_GELESEN nicht erlaubt");

  case APP_STATE_BUCHUNG_AKTION_AUSWAEHLEN:
    if (event->type == APP_EVENT_TIMEOUT) {
      return apply_transition(APP_STATE_IDLE, event->type);
    }
    return reject_transition(
        event->type,
        "Event im State APP_STATE_BUCHUNG_AKTION_AUSWAEHLEN nicht erlaubt");

  case APP_STATE_BUCHUNG_ERFOLGREICH:
    if (event->type == APP_EVENT_TIMEOUT) {
      return apply_transition(APP_STATE_IDLE, event->type);
    }
    return reject_transition(
        event->type,
        "Event im State APP_STATE_BUCHUNG_ERFOLGREICH nicht erlaubt");

  case APP_STATE_BUCHUNG_ABGELEHNT:
    if (event->type == APP_EVENT_TIMEOUT) {
      return apply_transition(APP_STATE_IDLE, event->type);
    }
    return reject_transition(
        event->type,
        "Event im State APP_STATE_BUCHUNG_ABGELEHNT nicht erlaubt");

  default:
    return reject_transition(event->type,
                             "State wird im switch nicht behandelt");
  }
}

esp_err_t app_state_machine_set_callback(app_state_change_cb_t callback) {
  s_state_change_cb = callback;
  return ESP_OK;
}

app_state_t app_state_machine_get_state(void) { return current_state; }

bool app_state_machine_is_pre_connection_phase(void) {
  return current_state == APP_STATE_STARTUP ||
         current_state == APP_STATE_SOFTAP_EINRICHTUNG ||
         current_state == APP_STATE_WARTE_AUF_WIFI_CONFIG;
}
