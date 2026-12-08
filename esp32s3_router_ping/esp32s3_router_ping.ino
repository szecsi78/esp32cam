#include <WiFi.h>
#include "lwip/ip_addr.h"
#include "ping/ping_sock.h"

const char* wifiName = "WIFI_NEVE";
const char* wifiPassword = "WIFI_JELSZAVA";

constexpr uint32_t pingIntervalMs = 2000;
constexpr uint32_t pingTimeoutMs = 1000;

esp_ping_handle_t pingSession = nullptr;
int lastWifiStatus = -1;
uint32_t lastStatusLog = 0;

void onPingSuccess(esp_ping_handle_t session, void*) {
  uint32_t roundTripMs = 0;
  esp_ping_get_profile(session, ESP_PING_PROF_TIMEGAP,
                       &roundTripMs, sizeof(roundTripMs));
  Serial.printf("[%lu ms] PING OK: %lu ms | RSSI: %ld dBm\n",
                (unsigned long)millis(), (unsigned long)roundTripMs,
                (long)WiFi.RSSI());
}

void onPingTimeout(esp_ping_handle_t, void*) {
  const auto status = WiFi.status();
  Serial.printf("[%lu ms] PING TIMEOUT: %lu ms | Wi-Fi status: %d",
                (unsigned long)millis(), (unsigned long)pingTimeoutMs, (int)status);
  if (status == WL_CONNECTED) {
    Serial.printf(" | RSSI: %ld dBm", (long)WiFi.RSSI());
  }
  Serial.println();
}

void startGatewayPing(const IPAddress& gateway) {
  const String gatewayText = gateway.toString();
  esp_ping_config_t config = ESP_PING_DEFAULT_CONFIG();
  if (!ipaddr_aton(gatewayText.c_str(), &config.target_addr)) {
    Serial.println("Hibas atjarocim.");
    return;
  }
  config.count = ESP_PING_COUNT_INFINITE;
  config.interval_ms = pingIntervalMs;
  config.timeout_ms = pingTimeoutMs;

  esp_ping_callbacks_t callbacks = {};
  callbacks.on_ping_success = onPingSuccess;
  callbacks.on_ping_timeout = onPingTimeout;

  esp_err_t error = esp_ping_new_session(&config, &callbacks, &pingSession);
  if (error == ESP_OK) {
    error = esp_ping_start(pingSession);
    if (error == ESP_OK) {
      Serial.printf("Ping cel: %s\n", gatewayText.c_str());
      return;
    }
    esp_ping_delete_session(pingSession);
  }
  pingSession = nullptr;
  Serial.printf("Ping inditasi hiba: %s\n", esp_err_to_name(error));
}

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("ESP32-S3 router ping teszt");
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
  WiFi.begin(wifiName, wifiPassword);
}

void loop() {
  const auto status = WiFi.status();
  const uint32_t now = millis();
  if (status != lastWifiStatus ||
      (status != WL_CONNECTED && now - lastStatusLog >= 5000)) {
    lastWifiStatus = status;
    lastStatusLog = now;
    if (status == WL_CONNECTED) {
      Serial.printf("[%lu ms] Wi-Fi OK | ESP IP: %s | atjaro: %s\n",
                    (unsigned long)now, WiFi.localIP().toString().c_str(),
                    WiFi.gatewayIP().toString().c_str());
    } else {
      Serial.printf("[%lu ms] Wi-Fi nincs csatlakozva | status: %d\n",
                    (unsigned long)now, (int)status);
    }
  }

  if (status == WL_CONNECTED && pingSession == nullptr) {
    const IPAddress gateway = WiFi.gatewayIP();
    if (gateway != IPAddress(0, 0, 0, 0)) startGatewayPing(gateway);
    delay(1000);
  }
  delay(100);
}
