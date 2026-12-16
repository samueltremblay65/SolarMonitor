
#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include "secrets.h"

const char* DONGLE_URL = "http://10.10.10.1/fdbg.cgi";

const unsigned long POLL_INTERVAL = 60000;

uint32_t sequenceNumber = 0;

uint8_t receiverAddress[] = RECEIVER_MAC;

struct SolarData {
  uint32_t sequence;
  float soc;
  float pv1;
  float pv2;
  float solarToday;
  float loadToday;
  uint8_t validMask;
};

struct RegisterRequest {
  const char* name;
  const char* frame;
  float scale;
};

RegisterRequest registers[] = {
  {"soc", "01 03 00 B8 00 01 04 2F", 1.0},
  {"pv1", "01 03 00 BA 00 01 A5 EF", 1.0},
  {"pv2", "01 03 00 BB 00 01 F4 2F", 1.0},
  {"solar_today", "01 03 00 6C 00 01 44 17", 0.1},
  {"load_today", "01 03 00 54 00 01 C5 DA", 0.1}
};

const int REGISTER_COUNT = 5;

volatile bool sendComplete = false;
volatile esp_now_send_status_t sendStatus = ESP_NOW_SEND_FAIL;

void onDataSent(const wifi_tx_info_t* info, esp_now_send_status_t status) {
  sendStatus = status;
  sendComplete = true;
}

uint16_t modbusCRC(const uint8_t* data, size_t len) {
  uint16_t crc = 0xFFFF;

  for (size_t i = 0; i < len; i++) {
    crc ^= data[i];

    for (int j = 0; j < 8; j++) {
      if (crc & 1) {
        crc = (crc >> 1) ^ 0xA001;
      } else {
        crc >>= 1;
      }
    }
  }

  return crc;
}

bool decodeResponse(String response, uint16_t &value) {
  uint8_t bytes[16];
  int count = 0;
  char buffer[128];

  response.trim();
  response.toCharArray(buffer, sizeof(buffer));

  char* token = strtok(buffer, " ");

  while (token != nullptr && count < 16) {
    bytes[count++] = (uint8_t)strtol(token, nullptr, 16);
    token = strtok(nullptr, " ");
  }

  if (count != 7) return false;
  if (bytes[0] != 0x01 || bytes[1] != 0x03 || bytes[2] != 0x02) return false;

  uint16_t calculatedCRC = modbusCRC(bytes, 5);
  uint16_t receivedCRC = bytes[5] | (bytes[6] << 8);

  if (calculatedCRC != receivedCRC) return false;

  value = (bytes[3] << 8) | bytes[4];
  return true;
}

bool readRegister(const char* frame, float scale, float &result) {
  HTTPClient http;
  WiFiClient client;

  if (!http.begin(client, DONGLE_URL)) return false;

  http.addHeader("Content-Type", "application/octet-stream");
  http.addHeader("Connection", "close");
  http.setConnectTimeout(5000);
  http.setTimeout(5000);
  http.setReuse(false);

  String body = "{\"data\":\"";
  body += frame;
  body += "\"}";

  int code = http.POST(body);

  if (code <= 0) {
    Serial.printf("Dongle HTTP error: %s\n", http.errorToString(code).c_str());
    http.end();
    return false;
  }

  String response = http.getString();
  http.end();

  StaticJsonDocument<256> doc;

  if (deserializeJson(doc, response)) {
    Serial.println("Invalid dongle JSON");
    return false;
  }

  String data = doc["data"] | "";

  if (data.length() == 0) return false;

  uint16_t rawValue;

  if (!decodeResponse(data, rawValue)) return false;

  result = rawValue * scale;
  return true;
}

void connectToDongle() {
  uint8_t protocol =
    WIFI_PROTOCOL_11B |
    WIFI_PROTOCOL_11G |
    WIFI_PROTOCOL_11N;

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  esp_wifi_set_protocol(WIFI_IF_STA, protocol);

  WiFi.disconnect(false, false);
  delay(300);

  Serial.println("Connecting to Sol-Ark...");

  while (WiFi.status() != WL_CONNECTED) {
    WiFi.begin(DONGLE_SSID, DONGLE_PASSWORD);

    unsigned long start = millis();

    while (WiFi.status() != WL_CONNECTED && millis() - start < 10000) {
      delay(500);
      Serial.print(".");
    }

    if (WiFi.status() != WL_CONNECTED) {
      Serial.println();
      Serial.println("Sol-Ark connection failed. Retrying...");
      WiFi.disconnect(false, false);
      delay(1000);
    }
  }

  Serial.println();
  Serial.println("Connected to Sol-Ark!");
  Serial.print("IP: ");
  Serial.println(WiFi.localIP());
}

bool sendViaEspNow(const SolarData& data) {
  Serial.println();
  Serial.println("Switching to ESP-NOW Long Range...");

  WiFi.disconnect(false, false);
  delay(500);

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);

  uint8_t protocol =
    WIFI_PROTOCOL_11B |
    WIFI_PROTOCOL_11G |
    WIFI_PROTOCOL_11N |
    WIFI_PROTOCOL_LR;

  esp_err_t result = esp_wifi_set_protocol(WIFI_IF_STA, protocol);

  if (result != ESP_OK) {
    Serial.printf("Protocol configuration failed: %s\n", esp_err_to_name(result));
    return false;
  }

  result = esp_wifi_set_channel(ESPNOW_CHANNEL, WIFI_SECOND_CHAN_NONE);

  if (result != ESP_OK) {
    Serial.printf("Channel configuration failed: %s\n", esp_err_to_name(result));
    return false;
  }

  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW initialization failed!");
    return false;
  }

  esp_now_register_send_cb(onDataSent);

  esp_now_peer_info_t peerInfo = {};
  memcpy(peerInfo.peer_addr, receiverAddress, 6);
  peerInfo.channel = ESPNOW_CHANNEL;
  peerInfo.encrypt = false;
  peerInfo.ifidx = WIFI_IF_STA;

  if (esp_now_add_peer(&peerInfo) != ESP_OK) {
    Serial.println("Failed to add receiver peer!");
    esp_now_deinit();
    return false;
  }

  bool success = false;

  for (int attempt = 1; attempt <= 3; attempt++) {
    sendComplete = false;

    Serial.printf("ESP-NOW send attempt %d...\n", attempt);

    result = esp_now_send(
      receiverAddress,
      (const uint8_t*)&data,
      sizeof(data)
    );

    if (result == ESP_OK) {
      unsigned long start = millis();

      while (!sendComplete && millis() - start < 3000) {
        delay(20);
      }

      if (sendComplete && sendStatus == ESP_NOW_SEND_SUCCESS) {
        Serial.println("ESP-NOW transmission successful!");
        success = true;
        break;
      }
    }

    Serial.println("ESP-NOW transmission failed.");
    delay(500);
  }

  esp_now_deinit();

  return success;
}

void setup() {
  Serial.begin(115200);
  delay(1000);

  Serial.println();
  Serial.println("==============================");
  Serial.println("Sol-Ark transmitter starting");
  Serial.println("==============================");
}

void loop() {
  static unsigned long lastPoll = 0;

  if (lastPoll != 0 && millis() - lastPoll < POLL_INTERVAL) {
    delay(100);
    return;
  }

  lastPoll = millis();

  connectToDongle();

  Serial.println();
  Serial.println("Polling Sol-Ark registers...");

  float values[REGISTER_COUNT] = {};
  bool valid[REGISTER_COUNT] = {};

  for (int i = 0; i < REGISTER_COUNT; i++) {
    valid[i] = readRegister(
      registers[i].frame,
      registers[i].scale,
      values[i]
    );

    Serial.printf("%s: ", registers[i].name);

    if (valid[i]) {
      Serial.println(values[i]);
    } else {
      Serial.println("READ FAILED");
    }

    delay(500);
  }

  SolarData data = {};

  data.sequence = ++sequenceNumber;
  data.soc = values[0];
  data.pv1 = values[1];
  data.pv2 = values[2];
  data.solarToday = values[3];
  data.loadToday = values[4];

  for (int i = 0; i < REGISTER_COUNT; i++) {
    if (valid[i]) {
      data.validMask |= (1 << i);
    }
  }

  sendViaEspNow(data);

  Serial.println();
  Serial.println("Returning to Sol-Ark WiFi...");

  connectToDongle();

  Serial.println("Ready for next polling cycle!");
  Serial.println("==============================");
}
