#include "esp_log.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include <string.h>

static const char *TAG = "DNS_SERVER";
static TaskHandle_t s_dns_task = NULL;
static int s_sock = -1;
static esp_ip4_addr_t s_answer_ip;

// Beantwortet jede DNS-Anfrage mit AP_IP (s_answer_ip)
static void dns_server_task(void *pvParameters) {
  uint8_t rx_buf[256];
  uint8_t tx_buf[sizeof(rx_buf) + 32];
  struct sockaddr_in client_addr;
  socklen_t addr_len = sizeof(client_addr);

  while (1) {
    addr_len = sizeof(client_addr);
    int len = recvfrom(s_sock, rx_buf, sizeof(rx_buf), 0,
                       (struct sockaddr *)&client_addr, &addr_len);
    if (len < 12) { // Minimaler DNS-Header = 12 Bytes
      if (len < 0)
        break; // Socket wurde geschlossen -> Task sauber beenden
      continue;
    }

    if (rx_buf[4] != 0 ||
        rx_buf[5] != 1) { // wir beantworten nur genau eine Frage
      continue;
    }

    // Ende der Frage finden: QNAME = Folge von Labels (Laenge + Bytes),
    // abgeschlossen mit einem Nullbyte, danach QTYPE(2) + QCLASS(2).
    // Kopieren wir nur bis hierher, bleiben eventuelle EDNS(0)-Records
    // im Additional-Bereich der Anfrage unberuecksichtigt.
    int qend = 12; // DNS-Header ist 12 Bytes
    while (qend < len && rx_buf[qend] != 0) {
      qend += rx_buf[qend] + 1;
    }
    qend += 5; // Nullbyte + QTYPE(2) + QCLASS(2)

    if (qend > len) { // kaputtes Paket -> verwerfen
      continue;
    }

    // nur Header + Frage kopieren, nicht die ganze Anfrage
    // Anfrage in Antwortpuffer kopieren
    memcpy(tx_buf, rx_buf, qend);

    // DNS Header Flags setzen: QR=1 (Response), AA=1, RCODE=0
    tx_buf[2] = 0x84;
    tx_buf[3] = 0x00;
    // QTYPE aus der Frage lesen um zwischen IPv4 und IPv6 zu unterscheiden:
    uint16_t qtype = (rx_buf[qend - 4] << 8) | rx_buf[qend - 3];
    int pos = qend; // Antwort haengt direkt an der Frage an
    // Answer Count (ANCOUNT) = 1
    tx_buf[6] = 0x00;
    tx_buf[7] = 0x01;

    // Authority & Additional RRs auf 0 setzen
    tx_buf[8] = 0x00;
    tx_buf[9] = 0x00;
    tx_buf[10] = 0x00;
    tx_buf[11] = 0x00;

    // Answer-Sektion anhängen (Pointer auf Query-Name bei Offset 0x0C)
    if (qtype ==
        28) { // AAAA (IPv6) Wir antworten mit nicht erreichbar, damit auf IPv4
              // zurückgefallen wird. Im SoftAP bieten wir kein IPv6 an.
      tx_buf[pos++] = 0xC0;
      tx_buf[pos++] = 0x0C;
      tx_buf[pos++] = 0x00;
      tx_buf[pos++] = 28; // Type AAAA
      tx_buf[pos++] = 0x00;
      tx_buf[pos++] = 0x01; // Class IN
      tx_buf[pos++] = 0x00;
      tx_buf[pos++] = 0x00;
      tx_buf[pos++] = 0x00;
      tx_buf[pos++] = 0x3C; // TTL 60
      tx_buf[pos++] = 0x00;
      tx_buf[pos++] = 16;          // 16 Bytes
      memset(&tx_buf[pos], 0, 16); // "::" = nicht erreichbar
      pos += 16;
    } else { // A + alles andere -> AP-IP
      tx_buf[pos++] = 0xC0;
      tx_buf[pos++] = 0x0C; // Name Pointer
      tx_buf[pos++] = 0x00;
      tx_buf[pos++] = 0x01; // Type A (IPv4)
      tx_buf[pos++] = 0x00;
      tx_buf[pos++] = 0x01; // Class IN
      tx_buf[pos++] = 0x00;
      tx_buf[pos++] = 0x00;
      tx_buf[pos++] = 0x00;
      tx_buf[pos++] = 0x3C; // TTL: 60 Sekunden
      tx_buf[pos++] = 0x00;
      tx_buf[pos++] = 0x04;                       // Data Length: 4 Bytes
      memcpy(&tx_buf[pos], &s_answer_ip.addr, 4); // A-Record: 4 Bytes
      pos += 4;
    }
    sendto(s_sock, tx_buf, pos, 0, (struct sockaddr *)&client_addr, addr_len);
  }

  s_dns_task = NULL;
  vTaskDelete(NULL);
}

esp_err_t dns_server_start(void) {
  if (s_sock >= 0)
    return ESP_OK;

  s_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (s_sock < 0) {
    ESP_LOGE(TAG, "Socket creation failed");
    return ESP_FAIL;
  }

  esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
  if (!netif) {
    ESP_LOGE(TAG, "Netzwerk Interface für AP konnte nicht ausgelesen werden.");
    close(s_sock);
    s_sock = -1;
    return ESP_ERR_INVALID_STATE;
  }
  esp_netif_ip_info_t ip_info;
  if (esp_netif_get_ip_info(netif, &ip_info) != ESP_OK) {
    ESP_LOGE(TAG, "Konnte AP-IP nicht aus netif auslesen.");
    close(s_sock);
    s_sock = -1;
    return ESP_ERR_INVALID_ARG;
  }
  struct sockaddr_in server_addr = {
      .sin_family = AF_INET,
      .sin_port = htons(53),
      .sin_addr = {ip_info.ip.addr},
  };

  s_answer_ip = ip_info.ip;
  if (bind(s_sock, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) {
    ESP_LOGE(TAG, "Socket bind failed");
    close(s_sock);
    s_sock = -1;
    return ESP_FAIL;
  }

  if (xTaskCreate(dns_server_task, "dns_server", 3072, NULL, 5, &s_dns_task) !=
      pdPASS) {
    ESP_LOGE(TAG, "DNS-Task konnte nicht erstellt werden");
    close(s_sock);
    s_sock = -1;
    s_dns_task = NULL;
    return ESP_ERR_NO_MEM;
  }
  ESP_LOGI(TAG, "DNS-Redirect gestartet");
  return ESP_OK;
}

void dns_server_stop(void) {
  if (s_sock >= 0) {
    shutdown(s_sock, SHUT_RDWR); // weckt recvfrom() im DNS-Task garantiert auf
    close(s_sock); // Bricht recvfrom() ab und beendet den Task sauber
    s_sock = -1;
  }
  // warten, bis der Task wirklich weg ist
  int waited_ms = 0;
  while (s_dns_task != NULL && waited_ms < 1000) {
    vTaskDelay(pdMS_TO_TICKS(10));
    waited_ms += 10;
  }
  if (s_dns_task != NULL) {
    ESP_LOGW(TAG, "DNS-Task reagiert nicht auf shutdown – fahre trotzdem fort");
  }
}
