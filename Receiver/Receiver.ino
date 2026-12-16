
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include "secrets.h"

struct SolarData {
  uint32_t sequence;
  float soc;
  float pv1;
  float pv2;
  float solarToday;
  float loadToday;
  uint8_t validMask;
};

portMUX_TYPE packetMux = portMUX_INITIALIZER_UNLOCKED;

SolarData receivedData;
volatile bool newDataReceived = false;

void onDataReceived(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
  if (len != sizeof(SolarData)) return;

  portENTER_CRITICAL(&packetMux);
  memcpy(&receivedData, data, sizeof(SolarData));
  newDataReceived = true;
  portEXIT_CRITICAL(&packetMux);
}

bool sendToServer(const SolarData& data) {
  String url = String(SERVER_URL);

  url += "?seq=" + String(data.sequence);

  url += "&soc_pct=";
  url += (data.validMask & 1) ? String(data.soc, 1) : "";

  url += "&pv1_w=";
  url += (data.validMask & 2) ? String(data.pv1, 0) : "";

  url += "&pv2_w=";
  url += (data.validMask & 4) ? String(data.pv2, 0) : "";

  url += "&pv_total_w=";
  url += ((data.validMask & 6) == 6) ? String(data.pv1 + data.pv2, 0) : "";

  url += "&solar_today_kwh=";
  url += (data.validMask & 8) ? String(data.solarToday, 1) : "";

  url += "&load_today_kwh=";
  url += (data.validMask & 16) ? String(data.loadToday, 1) : "";

  for (int attempt = 1; attempt <= 3; attempt++) {
    if (WiFi.status() != WL_CONNECTED) {
      Serial.println("Home WiFi disconnected!");
      return false;
    }

    Serial.printf("Server upload attempt %d...\n", attempt);

    WiFiClientSecure client;
    client.setInsecure();
    client.setTimeout(20000);
    client.setHandshakeTimeout(10);

    HTTPClient http;
    http.setConnectTimeout(15000);
    http.setTimeout(20000);
    http.setReuse(false);

    if (http.begin(client, url)) {
      http.addHeader("Connection", "close");

      int code = http.GET();

      if (code >= 200 && code < 300) {
        Serial.printf("Upload successful: HTTP %d\n", code);
        Serial.println(http.getString());
        http.end();
        return true;
      }

      if (code > 0) {
        Serial.printf("Server returned HTTP %d\n", code);
        Serial.println(http.getString());

        http.end();

        if (code >= 400 && code < 500) {
          Serial.println("Request rejected. Not retrying.");
          return false;
        }
      } else {
        Serial.printf("HTTP error: %s\n", http.errorToString(code).c_str());
        http.end();
      }
    } else {
      Serial.println("HTTPS initialization failed!");
    }

    if (attempt < 3) delay(2000);
  }

  Serial.println("All server upload attempts failed.");
  return false;
}

void setup() {
  Serial.begin(115200);
  delay(1000);

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);

  Serial.println();
  Serial.println("Solar ESP-NOW receiver starting...");
  Serial.print("Receiver MAC: ");
  Serial.println(WiFi.macAddress());

  WiFi.begin(HOME_SSID, HOME_PASSWORD);

  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }

  Serial.println();
  Serial.println("Connected to home WiFi!");
  Serial.print("IP address: ");
  Serial.println(WiFi.localIP());

  Serial.printf("Home WiFi channel: %d\n", WiFi.channel());

  if (WiFi.channel() != ESPNOW_CHANNEL) {
    Serial.println("WARNING: ESPNOW_CHANNEL does not match home WiFi channel!");
  }

  uint8_t protocol =
    WIFI_PROTOCOL_11B |
    WIFI_PROTOCOL_11G |
    WIFI_PROTOCOL_11N |
    WIFI_PROTOCOL_LR;

  esp_err_t result = esp_wifi_set_protocol(WIFI_IF_STA, protocol);

  if (result != ESP_OK) {
    Serial.printf("Protocol configuration failed: %s\n", esp_err_to_name(result));
  }

  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW initialization failed!");
    return;
  }

  esp_now_register_recv_cb(onDataReceived);

  Serial.println("ESP-NOW receiver ready!");
}

void loop() {
  SolarData data;
  bool hasData = false;

  portENTER_CRITICAL(&packetMux);

  if (newDataReceived) {
    memcpy(&data, &receivedData, sizeof(SolarData));
    newDataReceived = false;
    hasData = true;
  }

  portEXIT_CRITICAL(&packetMux);

  if (hasData) {
    Serial.println();
    Serial.println("==============================");
    Serial.printf("Received sequence: %lu\n", (unsigned long)data.sequence);

    if (data.validMask & 1) Serial.printf("SOC: %.1f%%\n", data.soc);
    if (data.validMask & 2) Serial.printf("PV1: %.0f W\n", data.pv1);
    if (data.validMask & 4) Serial.printf("PV2: %.0f W\n", data.pv2);
    if (data.validMask & 8) Serial.printf("Solar today: %.1f kWh\n", data.solarToday);
    if (data.validMask & 16) Serial.printf("Load today: %.1f kWh\n", data.loadToday);

    sendToServer(data);

    Serial.println("==============================");
  }

  delay(20);
}
