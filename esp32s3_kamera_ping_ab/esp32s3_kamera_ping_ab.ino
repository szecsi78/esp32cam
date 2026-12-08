#include <WiFi.h>
#include "esp_camera.h"
#include <atomic>
#include "lwip/ip_addr.h"
#include "ping/ping_sock.h"

const char* wifiName = "WIFI_NEVE";
const char* wifiPassword = "WIFI_JELSZAVA";

constexpr uint32_t pingIntervalMs = 2000;
constexpr uint32_t pingTimeoutMs = 1000;

esp_ping_handle_t pingSession = nullptr;
std::atomic<bool> cameraOn{false};
int lastWifiStatus = -1;
uint32_t lastStatusLog = 0;

void onPingSuccess(esp_ping_handle_t session, void*) {
  uint32_t roundTripMs = 0;
  esp_ping_get_profile(session, ESP_PING_PROF_TIMEGAP,
                       &roundTripMs, sizeof(roundTripMs));
  Serial.printf("[%lu ms] PING OK: %lu ms | CAM=%s | RSSI: %ld dBm\n",
                (unsigned long)millis(), (unsigned long)roundTripMs,
                cameraOn.load() ? "ON" : "OFF", (long)WiFi.RSSI());
}

void onPingTimeout(esp_ping_handle_t, void*) {
  const auto status = WiFi.status();
  Serial.printf("[%lu ms] PING TIMEOUT: %lu ms | CAM=%s | Wi-Fi status: %d",
                (unsigned long)millis(), (unsigned long)pingTimeoutMs,
                cameraOn.load() ? "ON" : "OFF", (int)status);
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

camera_config_t cameraConfig() {
  camera_config_t camera = {};
  // Freenove ESP32-S3 WROOM CAM
  camera.pin_pwdn = -1;
  camera.pin_reset = -1;
  camera.pin_xclk = 15;
  camera.pin_sccb_sda = 4;
  camera.pin_sccb_scl = 5;
  camera.pin_d0 = 11;
  camera.pin_d1 = 9;
  camera.pin_d2 = 8;
  camera.pin_d3 = 10;
  camera.pin_d4 = 12;
  camera.pin_d5 = 18;
  camera.pin_d6 = 17;
  camera.pin_d7 = 16;
  camera.pin_vsync = 6;
  camera.pin_href = 7;
  camera.pin_pclk = 13;
  camera.ledc_channel = LEDC_CHANNEL_0;
  camera.ledc_timer = LEDC_TIMER_0;
  camera.xclk_freq_hz = 16000000;
  camera.pixel_format = PIXFORMAT_JPEG;
  const bool hasPsram = psramFound();
  camera.frame_size = FRAMESIZE_QVGA;
  camera.jpeg_quality = 16;
  camera.fb_count = hasPsram ? 2 : 1;
  camera.fb_location = hasPsram ? CAMERA_FB_IN_PSRAM : CAMERA_FB_IN_DRAM;
  camera.grab_mode = hasPsram ? CAMERA_GRAB_LATEST : CAMERA_GRAB_WHEN_EMPTY;
  return camera;
}

void toggleCamera() {
  if (cameraOn.load()) {
    const esp_err_t error = esp_camera_deinit();
    if (error == ESP_OK) {
      cameraOn.store(false);
      Serial.println("[CAM] OFF");
    } else {
      Serial.printf("[CAM] Stop failed: %s\n", esp_err_to_name(error));
    }
    return;
  }

  camera_config_t camera = cameraConfig();
  const esp_err_t error = esp_camera_init(&camera);
  if (error == ESP_OK) {
    cameraOn.store(true);
    Serial.printf("[CAM] ON | XCLK: %lu Hz\n", (unsigned long)camera.xclk_freq_hz);
  } else {
    Serial.printf("[CAM] Start failed: %s\n", esp_err_to_name(error));
  }
}

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("ESP32-S3 kamera es router ping A/B teszt");
  Serial.println("Kamera indulaskor OFF. Kuldd el a c betut a ki/be kapcsolashoz.");
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
  WiFi.begin(wifiName, wifiPassword);
}

void loop() {
  while (Serial.available()) {
    if (Serial.read() == 'c') toggleCamera();
  }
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
